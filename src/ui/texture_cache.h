#pragma once

#ifndef IMGUI_DEFINE_MATH_OPERATORS
#define IMGUI_DEFINE_MATH_OPERATORS
#endif
#include "imgui.h"

#include <string>
#include <unordered_map>

struct ID3D11Device;
struct ID3D11ShaderResourceView;

namespace rr::ui {

struct CachedTexture {
    ID3D11ShaderResourceView* srv = nullptr;
    int width = 0;
    int height = 0;
    bool attempted = false;
};

// Hitch-free lazy D3D11 texture cache for real ROB RUN item icons (`assets/icons/*.png`)
// and high-resolution map textures (`assets/maps/*.png`).
class TextureCache {
public:
    TextureCache() = default;
    ~TextureCache();

    TextureCache(const TextureCache&) = delete;
    TextureCache& operator=(const TextureCache&) = delete;

    void Initialize(ID3D11Device* device, const std::string& assets_root = "assets");
    void Shutdown();

    // Call once per frame to reset the per-frame decode budget (prevents scroll hitches)
    void BeginFrame(int max_loads_per_frame = 16);

    // Returns ImTextureID (0 if not available yet or missing on disk).
    // Tries `assets/icons/<icon_slug>.png`, then `<fallback_slug>.png`, plus exe-relative paths.
    ImTextureID GetItemIcon(const std::string& icon_slug, const std::string& fallback_slug = {});

    // Returns cached map texture info from `assets/maps/<map_id>.{png,jpg}`.
    const CachedTexture* GetMapTexture(const std::string& map_id);

    // Helper: draws a real item icon with crisp rounded framing, or a clean FontAwesome fallback glyph.
    void DrawItemIcon(ImDrawList* dl,
                      ImVec2 p0,
                      ImVec2 p1,
                      const std::string& icon_slug,
                      const std::string& fallback_slug,
                      const char* fallback_fa_icon,
                      ImU32 fallback_tint,
                      float rounding = 5.0f,
                      float alpha = 1.0f);

    int LoadedCount() const { return loaded_count_; }

private:
    bool LoadFileToSrv(const std::string& file_path, CachedTexture& out);
    std::string ResolveAssetPath(const char* subdir, const std::string& stem) const;

    ID3D11Device* device_ = nullptr;
    std::string assets_root_ = "assets";
    std::unordered_map<std::string, CachedTexture> item_cache_;
    std::unordered_map<std::string, CachedTexture> map_cache_;
    int frame_budget_remaining_ = 16;
    int loaded_count_ = 0;
};

} // namespace rr::ui
