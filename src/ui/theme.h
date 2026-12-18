#pragma once

#ifndef IMGUI_DEFINE_MATH_OPERATORS
#define IMGUI_DEFINE_MATH_OPERATORS
#endif

#include "imgui.h"
#include "imgui_internal.h"
#include "IconsFontAwesome6.h"

#include <cmath>
#include <cstdint>
#include <string>

namespace rr::ui {

inline ImVec4 Hex(unsigned rgb, float a = 1.0f) {
    return ImVec4(
        static_cast<float>((rgb >> 16) & 0xFF) / 255.0f,
        static_cast<float>((rgb >> 8) & 0xFF) / 255.0f,
        static_cast<float>(rgb & 0xFF) / 255.0f,
        a);
}

inline ImVec4 WithAlpha(ImVec4 c, float a) {
    c.w = a;
    return c;
}

inline ImVec4 MulAlpha(ImVec4 c, float mul) {
    c.w *= mul;
    return c;
}

inline ImU32 ColU32(const ImVec4& c) {
    return ImGui::ColorConvertFloat4ToU32(c);
}

inline ImU32 ColU32(ImVec4 c, float alpha_mul) {
    c.w *= alpha_mul;
    return ImGui::ColorConvertFloat4ToU32(c);
}

// Matte warm-charcoal obsidian studio palette for ROBRUN ASSISTANT.
// Accent (#D4A24C heist-brass) derived from ROB RUN's gold vault & Looty Bay coastal sun.
// Semantic tones are used strictly for meaning (value/safe, warning/collection, barter/heist, danger/drop).
struct Palette {
    // Surfaces (hue-tinted warm obsidian charcoal value steps)
    ImVec4 base          = Hex(0x0E0F12); // Window background & inset recessed controls
    ImVec4 surface       = Hex(0x15171C); // Cards, sidebar, secondary containers
    ImVec4 elevated      = Hex(0x1C1F26); // Raised buttons, popups, hovered rows
    ImVec4 elevated_hi   = Hex(0x232731); // Active/pressed raised control fill
    ImVec4 inset         = Hex(0x0E0F12); // Recessed inputs, slider tracks, off-switches
    ImVec4 border        = Hex(0x282C35); // Subtle warm structural border
    ImVec4 border_strong = Hex(0x373D4A); // Focused border / divider emphasis

    // Text hierarchy (high contrast >= 13:1 primary, >= 5.5:1 secondary)
    ImVec4 text          = Hex(0xF0F1F4); // Primary titles, active labels, numbers
    ImVec4 text_sec      = Hex(0x9BA1AE); // Secondary labels, unselected interactive tabs
    ImVec4 text_dim      = Hex(0x6C7382); // Disabled controls, subtle metadata

    // Single deliberate accent (heist brass / vault gold)
    ImVec4 accent        = Hex(0xD4A24C);
    ImVec4 accent_hover  = Hex(0xE1B363);
    ImVec4 accent_dim    = Hex(0x9E7531);
    ImVec4 on_accent     = Hex(0x0E0F12); // High-contrast ink over accent fills

    // Semantic status tones ONLY
    ImVec4 emerald       = Hex(0x3FB97C); // High value/slot, safe, extracted, good ping
    ImVec4 amber         = Hex(0xD4A24C); // Collection needed, warning, medium ping
    ImVec4 slate_blue    = Hex(0x5B9BD5); // Heist/barter utility, info
    ImVec4 crimson       = Hex(0xC95454); // Low value drop, KO/dead, danger, high ping
};

// Radius scale (never one uniform value across every surface)
namespace Radius {
constexpr float Inset  = 4.0f;
constexpr float Button = 5.0f;
constexpr float Badge  = 4.0f;
constexpr float Card   = 8.0f;
constexpr float Popup  = 8.0f;
constexpr float Window = 10.0f;
} // namespace Radius

// Spacing hierarchy (internal row <= card padding <= card gap <= outer margin)
namespace Space {
constexpr float Inner    = 6.0f;
constexpr float Row      = 8.0f;
constexpr float CardPadX = 14.0f;
constexpr float CardPadY = 12.0f;
constexpr float CardGap  = 14.0f;
constexpr float Margin   = 18.0f;
} // namespace Space

// Distinct loaded ImFont* tiers per size/weight (zero font scaling!)
struct FontSet {
    ImFont* body     = nullptr; // Inter Regular 14.5px + FA6 Solid
    ImFont* medium   = nullptr; // Inter Medium 14.5px + FA6 Solid
    ImFont* heading  = nullptr; // Inter SemiBold 17.5px + FA6 Solid
    ImFont* wordmark = nullptr; // Inter Bold 19.0px + FA6 Solid
    ImFont* meta     = nullptr; // Inter Medium 12.0px + FA6 Solid
    ImFont* kpi      = nullptr; // Inter Bold 24.0px + FA6 Solid
    ImFont* mono     = nullptr; // Inter SemiBold 13.5px + FA6 Solid (tabular metrics)
    bool    loaded   = false;
};

// Global theme & accessibility state
const Palette& Theme();
FontSet& Fonts();
bool& ReduceMotion();

// Overrides EVERY ImGuiCol_* that stock ImGui leaves blue by default.
void CoverStockBlues(ImGuiStyle& style, ImVec4 base, ImVec4 fill, ImVec4 accent);

// Applies the complete matte quiet-luxury studio ImGuiStyle.
void ApplyStudioStyle();

// Loads all distinct Inter + FontAwesome 6 font tiers with full Latin + Turkish glyph ranges.
// Searches `assets_root/fonts` (and executable-relative fallback). Safe to call once before first frame.
bool LoadStudioFonts(const std::string& assets_root = "assets");

// Frame-rate independent animation helpers (stored in current ImGui window state storage).
// All animations immediately snap to target when ReduceMotion() is enabled.
inline ImGuiID SubId(ImGuiID id, const char* tag) {
    return ImHashStr(tag, 0, id);
}

inline float AnimTo(ImGuiID id, float target, float speed = 15.0f) {
    ImGuiStorage* st = ImGui::GetStateStorage();
    if (!st) return target;
    if (ReduceMotion()) {
        st->SetFloat(id, target);
        return target;
    }
    float v = st->GetFloat(id, target);
    const float dt = ImMin(ImGui::GetIO().DeltaTime, 1.0f / 20.0f);
    v = ImLerp(v, target, 1.0f - std::exp(-speed * dt));
    if (ImFabs(v - target) < 0.001f) v = target;
    st->SetFloat(id, v);
    return v;
}

inline float Anim(ImGuiID id, bool on, float speed = 15.0f) {
    return AnimTo(id, on ? 1.0f : 0.0f, speed);
}

// Persistent HUD animation storage (independent of window lifetime)
ImGuiStorage& HudStore();

inline ImGuiID HudKey(const char* name, int idx = 0) {
    return ImHashStr(name, 0, static_cast<ImGuiID>(idx) * 2654435761u + 1u);
}

inline float SpringTo(ImGuiID id, float target, float stiffness = 240.0f, float damping = 26.0f, bool snap = false) {
    ImGuiStorage& s = HudStore();
    const ImGuiID vid = id ^ 0x5bd1e995u;
    float x = s.GetFloat(id, target);
    float v = s.GetFloat(vid, 0.0f);
    if (snap || ReduceMotion()) {
        s.SetFloat(id, target);
        s.SetFloat(vid, 0.0f);
        return target;
    }
    const float dt = ImMin(ImGui::GetIO().DeltaTime, 1.0f / 30.0f);
    v += ((target - x) * stiffness - v * damping) * dt;
    x += v * dt;
    if (ImFabs(target - x) < 0.002f && ImFabs(v) < 0.002f) {
        x = target;
        v = 0.0f;
    }
    s.SetFloat(id, x);
    s.SetFloat(vid, v);
    return x;
}

inline float FadeTo(ImGuiID id, bool on, float in_s = 0.14f, float out_s = 0.10f) {
    ImGuiStorage& s = HudStore();
    float t = s.GetFloat(id, on ? 1.0f : 0.0f);
    if (ReduceMotion()) {
        // Keep a crisp <=80ms plain fade or instant snap under reduced motion
        t = on ? 1.0f : 0.0f;
    } else {
        const float dt = ImMin(ImGui::GetIO().DeltaTime, 1.0f / 20.0f);
        t = ImSaturate(t + dt / (on ? in_s : -out_s));
    }
    s.SetFloat(id, t);
    return 1.0f - (1.0f - t) * (1.0f - t);
}

// Soft dark legibility halo / drop shadow outside a rect (never covers interior).
void SoftShadow(ImDrawList* dl, ImVec2 min, ImVec2 max, float rounding, ImVec4 col,
                float spread = 10.0f, int layers = 7);

// Semantic fading left status bar along rounded card left edge (only when representing live state).
struct BarStops {
    float a = 0.12f;
    float b = 0.45f;
    float c = 0.55f;
    float d = 0.88f;
};
void AccentBar(ImDrawList* dl, ImVec2 p0, ImVec2 p1, float r, float w, ImVec4 col,
               float alpha = 1.0f, const BarStops& stops = BarStops(), int slices = 20);

} // namespace rr::ui

// Expose menu::ReduceMotion() compatibility alias per menu-vault convention
namespace menu {
inline bool& ReduceMotion() {
    return rr::ui::ReduceMotion();
}
} // namespace menu
