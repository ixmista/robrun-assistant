#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "ui/texture_cache.h"
#include "ui/theme.h"

#include <d3d11.h>

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable: 4505 4244 4100)
#endif
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#if __has_include("stb_image.h")
#include "stb_image.h"
#elif __has_include("stb/stb_image.h")
#include "stb/stb_image.h"
#else
#include "../../vendor/stb/stb_image.h"
#endif
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>

#ifdef _WIN32
#include <Windows.h>
#endif

namespace rr::ui {

namespace {

std::string NormalizeStem(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_') {
            out.push_back(static_cast<char>(std::tolower(c)));
        } else if (c == ' ') {
            out.push_back('-');
        }
    }
    return out;
}

} // namespace

TextureCache::~TextureCache() {
    Shutdown();
}

void TextureCache::Initialize(ID3D11Device* device, const std::string& assets_root) {
    if (device_ != device) {
        Shutdown();
        device_ = device;
    }
    if (!assets_root.empty()) {
        assets_root_ = assets_root;
    }
}

void TextureCache::Shutdown() {
    for (auto& [k, tex] : item_cache_) {
        if (tex.srv) {
            tex.srv->Release();
            tex.srv = nullptr;
        }
    }
    for (auto& [k, tex] : map_cache_) {
        if (tex.srv) {
            tex.srv->Release();
            tex.srv = nullptr;
        }
    }
    item_cache_.clear();
    map_cache_.clear();
    loaded_count_ = 0;
    device_ = nullptr;
}

void TextureCache::BeginFrame(int max_loads_per_frame) {
    frame_budget_remaining_ = std::max(1, max_loads_per_frame);
}

std::string TextureCache::ResolveAssetPath(const char* subdir, const std::string& stem) const {
    if (stem.empty()) return {};
    namespace fs = std::filesystem;

    const char* exts[] = { ".png", ".jpg", ".jpeg" };
    auto try_base = [&](const fs::path& base) -> std::string {
        // Direct filename if caller passed extension
        const fs::path exact = base / subdir / stem;
        if (fs::exists(exact) && fs::is_regular_file(exact)) return exact.string();

        for (const char* ext : exts) {
            const fs::path p = base / subdir / (stem + ext);
            if (fs::exists(p) && fs::is_regular_file(p)) return p.string();
        }
        const std::string norm = NormalizeStem(stem);
        if (!norm.empty() && norm != stem) {
            for (const char* ext : exts) {
                const fs::path p = base / subdir / (norm + ext);
                if (fs::exists(p) && fs::is_regular_file(p)) return p.string();
            }
        }
        return {};
    };

    if (auto found = try_base(fs::path(assets_root_)); !found.empty()) return found;

#ifdef _WIN32
    wchar_t exe_buf[MAX_PATH] = {};
    if (GetModuleFileNameW(nullptr, exe_buf, MAX_PATH) > 0) {
        const fs::path exe_dir = fs::path(exe_buf).parent_path();
        if (auto found = try_base(exe_dir / "assets"); !found.empty()) return found;
        if (auto found = try_base(exe_dir.parent_path() / "assets"); !found.empty()) return found;
    }
#endif
    return {};
}

bool TextureCache::LoadFileToSrv(const std::string& file_path, CachedTexture& out) {
    if (!device_ || file_path.empty()) return false;

    int w = 0, h = 0, ch = 0;
    unsigned char* pixels = stbi_load(file_path.c_str(), &w, &h, &ch, 4);
    if (!pixels || w <= 0 || h <= 0) {
        if (pixels) stbi_image_free(pixels);
        return false;
    }

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = static_cast<UINT>(w);
    desc.Height = static_cast<UINT>(h);
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    D3D11_SUBRESOURCE_DATA init_data{};
    init_data.pSysMem = pixels;
    init_data.SysMemPitch = static_cast<UINT>(w * 4);

    ID3D11Texture2D* d3d_tex = nullptr;
    HRESULT hr = device_->CreateTexture2D(&desc, &init_data, &d3d_tex);
    stbi_image_free(pixels);
    if (FAILED(hr) || !d3d_tex) return false;

    D3D11_SHADER_RESOURCE_VIEW_DESC srv_desc{};
    srv_desc.Format = desc.Format;
    srv_desc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    srv_desc.Texture2D.MipLevels = 1;

    hr = device_->CreateShaderResourceView(d3d_tex, &srv_desc, &out.srv);
    d3d_tex->Release();
    if (SUCCEEDED(hr) && out.srv) {
        out.width = w;
        out.height = h;
        ++loaded_count_;
        return true;
    }
    return false;
}

ImTextureID TextureCache::GetItemIcon(const std::string& icon_slug, const std::string& fallback_slug) {
    if (!device_) return 0;
    const std::string key = !icon_slug.empty() ? icon_slug : fallback_slug;
    if (key.empty()) return 0;

    auto it = item_cache_.find(key);
    if (it != item_cache_.end()) {
        return reinterpret_cast<ImTextureID>(it->second.srv);
    }

    if (frame_budget_remaining_ <= 0) {
        return 0; // Defer to next frame so scrolling stays buttery smooth
    }
    --frame_budget_remaining_;

    CachedTexture tex{};
    tex.attempted = true;
    std::string path = ResolveAssetPath("icons", icon_slug);
    if (path.empty() && !fallback_slug.empty() && fallback_slug != icon_slug) {
        path = ResolveAssetPath("icons", fallback_slug);
    }
    if (!path.empty()) {
        LoadFileToSrv(path, tex);
    }
    auto [inserted, _] = item_cache_.emplace(key, tex);
    return reinterpret_cast<ImTextureID>(inserted->second.srv);
}

const CachedTexture* TextureCache::GetMapTexture(const std::string& map_id) {
    if (!device_ || map_id.empty()) return nullptr;

    auto it = map_cache_.find(map_id);
    if (it != map_cache_.end()) {
        return &it->second;
    }

    CachedTexture tex{};
    tex.attempted = true;
    const std::string path = ResolveAssetPath("maps", map_id);
    if (!path.empty()) {
        LoadFileToSrv(path, tex);
    }
    auto [inserted, _] = map_cache_.emplace(map_id, tex);
    return &inserted->second;
}

void TextureCache::DrawItemIcon(ImDrawList* dl,
                                ImVec2 p0,
                                ImVec2 p1,
                                const std::string& icon_slug,
                                const std::string& fallback_slug,
                                const char* fallback_fa_icon,
                                ImU32 fallback_tint,
                                float rounding,
                                float alpha) {
    if (!dl) return;
    const ImTextureID tex = GetItemIcon(icon_slug, fallback_slug);
    if (tex != 0) {
        // Aspect-fit inside p0..p1 with 2px inner padding so icons never clip or stretch
        const std::string key = !icon_slug.empty() ? icon_slug : fallback_slug;
        auto it = item_cache_.find(key);
        ImVec2 ip0 = p0 + ImVec2(2.0f, 2.0f);
        ImVec2 ip1 = p1 - ImVec2(2.0f, 2.0f);
        if (it != item_cache_.end() && it->second.width > 0 && it->second.height > 0) {
            const float bw = ip1.x - ip0.x;
            const float bh = ip1.y - ip0.y;
            const float aspect = static_cast<float>(it->second.width) / static_cast<float>(it->second.height);
            float dw = bw, dh = bh;
            if (bw / ImMax(1.0f, bh) > aspect) {
                dw = bh * aspect;
            } else {
                dh = bw / ImMax(0.01f, aspect);
            }
            const ImVec2 center = (ip0 + ip1) * 0.5f;
            ip0 = ImVec2(std::floor(center.x - dw * 0.5f), std::floor(center.y - dh * 0.5f));
            ip1 = ImVec2(std::floor(center.x + dw * 0.5f), std::floor(center.y + dh * 0.5f));
        }
        const ImU32 tint = IM_COL32(255, 255, 255, static_cast<int>(ImClamp(alpha, 0.0f, 1.0f) * 255.0f));
        dl->AddImageRounded(tex, ip0, ip1, ImVec2(0, 0), ImVec2(1, 1), tint, rounding);
        return;
    }

    // Clean FontAwesome fallback glyph centered in box
    const char* glyph = (fallback_fa_icon && fallback_fa_icon[0]) ? fallback_fa_icon : ICON_FA_BOXES_STACKED;
    const ImVec2 gs = ImGui::CalcTextSize(glyph);
    const ImVec2 c = (p0 + p1) * 0.5f;
    dl->AddText(ImVec2(std::floor(c.x - gs.x * 0.5f), std::floor(c.y - gs.y * 0.5f)), fallback_tint, glyph);
}

} // namespace rr::ui
