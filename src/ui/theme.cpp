#include "theme.h"

#include <filesystem>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#endif

namespace rr::ui {

const Palette& Theme() {
    static const Palette kPalette{};
    return kPalette;
}

FontSet& Fonts() {
    static FontSet kFonts{};
    return kFonts;
}

bool& ReduceMotion() {
    static bool kReduceMotion = false;
    return kReduceMotion;
}

ImGuiStorage& HudStore() {
    static ImGuiStorage kStore{};
    return kStore;
}

void CoverStockBlues(ImGuiStyle& s, ImVec4 base, ImVec4 fill, ImVec4 accent) {
    const Palette& p = Theme();
    ImVec4* c = s.Colors;

    c[ImGuiCol_TitleBg]             = base;
    c[ImGuiCol_TitleBgActive]       = p.surface;
    c[ImGuiCol_TitleBgCollapsed]    = base;
    c[ImGuiCol_MenuBarBg]           = p.surface;

    c[ImGuiCol_Separator]           = p.border;
    c[ImGuiCol_SeparatorHovered]    = accent;
    c[ImGuiCol_SeparatorActive]     = accent;

    c[ImGuiCol_ResizeGrip]          = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
    c[ImGuiCol_ResizeGripHovered]   = WithAlpha(accent, 0.42f);
    c[ImGuiCol_ResizeGripActive]    = WithAlpha(accent, 0.72f);

    c[ImGuiCol_Tab]                 = base;
    c[ImGuiCol_TabHovered]          = WithAlpha(accent, 0.22f);
#if IMGUI_VERSION_NUM >= 19090
    c[ImGuiCol_TabSelected]               = fill;
    c[ImGuiCol_TabSelectedOverline]       = accent;
    c[ImGuiCol_TabDimmed]                 = base;
    c[ImGuiCol_TabDimmedSelected]         = fill;
    c[ImGuiCol_TabDimmedSelectedOverline] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
#else
    c[ImGuiCol_TabActive]           = fill;
    c[ImGuiCol_TabUnfocused]        = base;
    c[ImGuiCol_TabUnfocusedActive]  = fill;
#endif

    c[ImGuiCol_TableHeaderBg]       = p.elevated;
    c[ImGuiCol_TableBorderStrong]   = p.border;
    c[ImGuiCol_TableBorderLight]    = WithAlpha(p.border, 0.55f);
    c[ImGuiCol_TableRowBg]          = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
    c[ImGuiCol_TableRowBgAlt]       = WithAlpha(p.elevated, 0.28f);

    c[ImGuiCol_PlotLines]           = accent;
    c[ImGuiCol_PlotLinesHovered]    = p.accent_hover;
    c[ImGuiCol_PlotHistogram]       = accent;
    c[ImGuiCol_PlotHistogramHovered]= p.accent_hover;

    c[ImGuiCol_DragDropTarget]      = accent;
    c[ImGuiCol_NavWindowingHighlight] = WithAlpha(accent, 0.70f);
    c[ImGuiCol_NavWindowingDimBg]   = ImVec4(0.05f, 0.06f, 0.07f, 0.55f);

#if IMGUI_VERSION_NUM >= 19100
    c[ImGuiCol_TextLink]            = accent;
#endif
#if IMGUI_VERSION_NUM >= 19140
    c[ImGuiCol_NavCursor]           = accent;
#else
    c[ImGuiCol_NavHighlight]        = accent;
#endif
}

void ApplyStudioStyle() {
    const Palette& p = Theme();
    ImGuiStyle& s = ImGui::GetStyle();

    // Distinct radius scale (never one uniform rounding everywhere)
    s.WindowRounding    = Radius::Window;
    s.ChildRounding     = Radius::Card;
    s.PopupRounding     = Radius::Popup;
    s.FrameRounding     = Radius::Inset;
    s.GrabRounding      = 3.0f;
    s.TabRounding       = Radius::Button;
    s.ScrollbarRounding = 4.0f;

    // Crisp hairline borders for matte quiet-luxury separation
    s.WindowBorderSize  = 1.0f;
    s.ChildBorderSize   = 1.0f;
    s.PopupBorderSize   = 1.0f;
    s.FrameBorderSize   = 1.0f;
    s.TabBorderSize     = 0.0f;

    // Deliberate spacing hierarchy: internal < row < card < outer margin
    s.WindowPadding     = ImVec2(Space::Margin, Space::Margin);
    s.FramePadding      = ImVec2(10.0f, 6.0f);
    s.CellPadding       = ImVec2(10.0f, 6.0f);
    s.ItemSpacing       = ImVec2(Space::Row, Space::Row);
    s.ItemInnerSpacing  = ImVec2(Space::Inner, 4.0f);
    s.ScrollbarSize     = 7.0f;
    s.GrabMinSize       = 10.0f;
    s.ButtonTextAlign   = ImVec2(0.5f, 0.5f);
    s.AntiAliasedLines  = true;
    s.AntiAliasedFill   = true;

    ImVec4* c = s.Colors;
    c[ImGuiCol_Text]                 = p.text;
    c[ImGuiCol_TextDisabled]         = p.text_dim;
    c[ImGuiCol_WindowBg]             = p.base;
    c[ImGuiCol_ChildBg]              = p.surface;
    c[ImGuiCol_PopupBg]              = p.elevated;
    c[ImGuiCol_Border]               = p.border;
    c[ImGuiCol_BorderShadow]         = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);

    // Recessed inset controls clearly darker than card surface (#0E0F12 on #15171C)
    c[ImGuiCol_FrameBg]              = p.inset;
    c[ImGuiCol_FrameBgHovered]       = p.elevated;
    c[ImGuiCol_FrameBgActive]        = p.elevated_hi;

    // Raised matte buttons
    c[ImGuiCol_Button]               = p.elevated;
    c[ImGuiCol_ButtonHovered]        = p.elevated_hi;
    c[ImGuiCol_ButtonActive]         = WithAlpha(p.accent, 0.28f);

    // Selection / headers
    c[ImGuiCol_Header]               = WithAlpha(p.accent, 0.16f);
    c[ImGuiCol_HeaderHovered]        = WithAlpha(p.accent, 0.24f);
    c[ImGuiCol_HeaderActive]         = WithAlpha(p.accent, 0.34f);

    c[ImGuiCol_CheckMark]            = p.accent;
    c[ImGuiCol_SliderGrab]           = p.accent;
    c[ImGuiCol_SliderGrabActive]     = p.accent_hover;

    c[ImGuiCol_ScrollbarBg]          = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
    c[ImGuiCol_ScrollbarGrab]        = p.border_strong;
    c[ImGuiCol_ScrollbarGrabHovered] = p.text_sec;
    c[ImGuiCol_ScrollbarGrabActive]  = p.accent;

    c[ImGuiCol_TextSelectedBg]       = WithAlpha(p.accent, 0.30f);
    c[ImGuiCol_ModalWindowDimBg]     = ImVec4(0.04f, 0.05f, 0.06f, 0.65f);

    // Guarantee ZERO leftover stock ImGui blue anywhere
    CoverStockBlues(s, p.base, p.elevated, p.accent);
}

namespace {

std::filesystem::path ResolveFontPath(const std::string& assets_root, const char* filename) {
    namespace fs = std::filesystem;
    const fs::path direct = fs::path(assets_root) / "fonts" / filename;
    if (fs::exists(direct)) return direct;

#ifdef _WIN32
    wchar_t exe_buf[MAX_PATH] = {};
    if (GetModuleFileNameW(nullptr, exe_buf, MAX_PATH) > 0) {
        const fs::path exe_dir = fs::path(exe_buf).parent_path();
        const fs::path near_exe = exe_dir / "assets" / "fonts" / filename;
        if (fs::exists(near_exe)) return near_exe;
        const fs::path parent_assets = exe_dir.parent_path() / "assets" / "fonts" / filename;
        if (fs::exists(parent_assets)) return parent_assets;
    }
#endif
    return {};
}

// Glyph ranges supporting English + full Turkish (ğ, Ğ, ş, Ş, ı, İ, ö, Ö, ü, Ü, ç, Ç) + punctuation/arrows
const ImWchar* GetLatinTurkishRanges() {
    static const ImWchar kRanges[] = {
        0x0020, 0x00FF, // Basic Latin + Latin-1 Supplement (Ç, Ö, Ü, ç, ö, ü)
        0x0100, 0x017F, // Latin Extended-A (Ğ, ğ, İ, ı, Ş, ş)
        0x2010, 0x203A, // Dashes, quotes, bullet, ellipsis
        0x20AC, 0x20AC, // Euro sign
        0x2190, 0x2193, // Arrows
        0,
    };
    return kRanges;
}

const ImWchar* GetFaRanges() {
    static const ImWchar kFaRanges[] = { ICON_MIN_FA, ICON_MAX_16_FA, 0 };
    return kFaRanges;
}

ImFont* LoadTierWithIcons(ImGuiIO& io,
                          const std::filesystem::path& text_ttf,
                          float text_px,
                          const std::filesystem::path& fa_ttf,
                          float icon_px) {
    if (text_ttf.empty()) return nullptr;

    ImFontConfig text_cfg;
    text_cfg.OversampleH = 2;
    text_cfg.OversampleV = 2;
    text_cfg.PixelSnapH  = true;

    const std::string text_path_u8 = text_ttf.string();
    ImFont* font = io.Fonts->AddFontFromFileTTF(text_path_u8.c_str(), text_px, &text_cfg, GetLatinTurkishRanges());
    if (!font) return nullptr;

    if (!fa_ttf.empty()) {
        ImFontConfig icon_cfg;
        icon_cfg.MergeMode        = true;
        icon_cfg.PixelSnapH       = true;
        icon_cfg.GlyphMinAdvanceX = icon_px + 2.0f;
        icon_cfg.GlyphOffset      = ImVec2(0.0f, 0.5f);
        const std::string fa_path_u8 = fa_ttf.string();
        io.Fonts->AddFontFromFileTTF(fa_path_u8.c_str(), icon_px, &icon_cfg, GetFaRanges());
    }
    return font;
}

} // namespace

bool LoadStudioFonts(const std::string& assets_root) {
    ImGuiIO& io = ImGui::GetIO();
    FontSet& f = Fonts();

    const auto regular  = ResolveFontPath(assets_root, "Inter-Regular.ttf");
    const auto medium   = ResolveFontPath(assets_root, "Inter-Medium.ttf");
    const auto semibold = ResolveFontPath(assets_root, "Inter-SemiBold.ttf");
    const auto bold     = ResolveFontPath(assets_root, "Inter-Bold.ttf");
    const auto fa_solid = ResolveFontPath(assets_root, "fa-solid-900.ttf");

    if (regular.empty()) {
        f.body = io.Fonts->AddFontDefault();
        f.medium = f.heading = f.wordmark = f.meta = f.kpi = f.mono = f.body;
        io.FontDefault = f.body;
        f.loaded = false;
        return false;
    }

    const auto& med_or_reg  = medium.empty() ? regular : medium;
    const auto& semi_or_reg = semibold.empty() ? med_or_reg : semibold;
    const auto& bold_or_reg = bold.empty() ? semi_or_reg : bold;

    f.body     = LoadTierWithIcons(io, regular,     14.5f, fa_solid, 13.0f);
    f.medium   = LoadTierWithIcons(io, med_or_reg,  14.5f, fa_solid, 13.0f);
    f.heading  = LoadTierWithIcons(io, semi_or_reg, 17.5f, fa_solid, 15.0f);
    f.wordmark = LoadTierWithIcons(io, bold_or_reg, 19.0f, fa_solid, 16.0f);
    f.meta     = LoadTierWithIcons(io, med_or_reg,  12.0f, fa_solid, 11.0f);
    f.kpi      = LoadTierWithIcons(io, bold_or_reg, 24.0f, fa_solid, 18.0f);
    f.mono     = LoadTierWithIcons(io, semi_or_reg, 13.5f, fa_solid, 12.0f);

    if (!f.body) {
        f.body = io.Fonts->AddFontDefault();
    }
    if (!f.medium)   f.medium   = f.body;
    if (!f.heading)  f.heading  = f.body;
    if (!f.wordmark) f.wordmark = f.heading;
    if (!f.meta)     f.meta     = f.body;
    if (!f.kpi)      f.kpi      = f.wordmark;
    if (!f.mono)     f.mono     = f.medium;

    io.FontDefault = f.body;
    f.loaded = true;
    return true;
}

void SoftShadow(ImDrawList* dl, ImVec2 min, ImVec2 max, float rounding, ImVec4 col,
                float spread, int layers) {
    if (!dl || layers <= 0 || col.w <= 0.001f) return;
    const float step = spread / static_cast<float>(layers);
    dl->PushClipRectFullScreen();
    for (int i = 0; i < layers; ++i) {
        const float k = static_cast<float>(i) / static_cast<float>(layers);
        const float off = step * (static_cast<float>(i) + 0.5f);
        ImVec4 c = col;
        c.w = col.w * (1.0f - k) * (1.0f - k);
        dl->AddRect(
            ImVec2(min.x - off, min.y - off),
            ImVec2(max.x + off, max.y + off),
            ColU32(c),
            rounding + off,
            0,
            step + 0.5f);
    }
    dl->PopClipRect();
}

static float EvalBarAlpha(float t, const BarStops& s) {
    if (t <= s.a || t >= s.d) return 0.0f;
    if (t < s.b) return (t - s.a) / ImMax(s.b - s.a, 1e-4f);
    if (t <= s.c) return 1.0f;
    return 1.0f - (t - s.c) / ImMax(s.d - s.c, 1e-4f);
}

void AccentBar(ImDrawList* dl, ImVec2 p0, ImVec2 p1, float r, float w, ImVec4 col,
               float alpha, const BarStops& stops, int slices) {
    if (!dl || alpha <= 0.001f || slices <= 0) return;
    const float h = p1.y - p0.y;
    if (h <= 1.0f) return;
    r = ImMin(r, ImMin(h, p1.x - p0.x) * 0.5f);

    auto edge = [&](float y) {
        const float dy = y < r ? (r - y) : (y > h - r ? (y - (h - r)) : 0.0f);
        return r - std::sqrt(ImMax(r * r - dy * dy, 0.0f));
    };

    const ImVec2 uv = ImGui::GetFontTexUvWhitePixel();
    for (int i = 0; i < slices; ++i) {
        const float y0 = h * static_cast<float>(i) / static_cast<float>(slices);
        const float y1 = h * static_cast<float>(i + 1) / static_cast<float>(slices);
        const float x0 = ImMax(edge(y0), edge(y1));
        if (x0 >= w) continue;
        const ImU32 c0 = ColU32(col, alpha * EvalBarAlpha(y0 / h, stops));
        const ImU32 c1 = ColU32(col, alpha * EvalBarAlpha(y1 / h, stops));
        if (((c0 | c1) & IM_COL32_A_MASK) == 0) continue;

        const ImDrawIdx idx0 = static_cast<ImDrawIdx>(dl->_VtxCurrentIdx);
        dl->PrimReserve(6, 4);
        dl->PrimWriteVtx(ImVec2(p0.x + x0, p0.y + y0), uv, c0);
        dl->PrimWriteVtx(ImVec2(p0.x + w,  p0.y + y0), uv, c0);
        dl->PrimWriteVtx(ImVec2(p0.x + w,  p0.y + y1), uv, c1);
        dl->PrimWriteVtx(ImVec2(p0.x + x0, p0.y + y1), uv, c1);
        dl->PrimWriteIdx(idx0);
        dl->PrimWriteIdx(static_cast<ImDrawIdx>(idx0 + 1));
        dl->PrimWriteIdx(static_cast<ImDrawIdx>(idx0 + 2));
        dl->PrimWriteIdx(idx0);
        dl->PrimWriteIdx(static_cast<ImDrawIdx>(idx0 + 2));
        dl->PrimWriteIdx(static_cast<ImDrawIdx>(idx0 + 3));
    }
}

} // namespace rr::ui
