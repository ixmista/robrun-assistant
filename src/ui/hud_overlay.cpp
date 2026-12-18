#include "ui/hud_overlay.h"
#include "ui/widgets.h"
#include "data/i18n.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace rr::ui {

ImVec4 HudOverlay::PriorityColor(LootPriority p) {
    const Palette& pal = Theme();
    switch (p) {
        case LootPriority::CollectionNeeded: return pal.amber;
        case LootPriority::HighValueSlot:    return pal.emerald;
        case LootPriority::HeistBarter:      return pal.slate_blue;
        case LootPriority::LowValueDrop:     return pal.crimson;
        case LootPriority::Neutral:
        default:                             return pal.text_sec;
    }
}

const char* HudOverlay::PriorityBadgeKey(LootPriority p) {
    switch (p) {
        case LootPriority::CollectionNeeded: return "scanner.priority.collection";
        case LootPriority::HighValueSlot:    return "scanner.priority.high_value";
        case LootPriority::HeistBarter:      return "scanner.priority.heist";
        case LootPriority::LowValueDrop:     return "scanner.priority.low_value";
        case LootPriority::Neutral:
        default:                             return "scanner.priority.neutral";
    }
}

void HudOverlay::Render(const HudContext& ctx) {
    const ImGuiIO& io = ImGui::GetIO();
    const ImVec2 ds = io.DisplaySize;
    if (ds.x < 100.0f || ds.y < 100.0f) return;

    const bool map_open = (ctx.map_overlay_open && *ctx.map_overlay_open);
    const float hud_alpha = FadeTo(HudKey("hud_visible"), ctx.settings.overlay_visible, 0.16f, 0.12f)
                            * ImClamp(ctx.settings.overlay_opacity, 0.25f, 1.0f);

    if (hud_alpha > 0.01f) {
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ds);
        const ImGuiWindowFlags flags =
            ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground |
            ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoSavedSettings |
            ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav;

        if (ImGui::Begin("##robrun_hud_canvas", nullptr, flags)) {
            ImDrawList* dl = ImGui::GetWindowDrawList();

            if (ctx.settings.show_status_pill) {
                RenderTopStatusCapsule(dl, ds, ctx, hud_alpha);
            }

            if (ctx.settings.show_pinned_heist_hud && !ctx.menu_open && !map_open) {
                RenderPinnedHeistChecklist(dl, ds, ctx, hud_alpha);
            }

            if (ctx.last_scan.valid && ctx.seconds_since_scan < 14.0) {
                const float scan_fade = (ctx.seconds_since_scan > 12.5)
                    ? ImSaturate(static_cast<float>((14.0 - ctx.seconds_since_scan) / 1.5))
                    : 1.0f;
                const float sa = hud_alpha * scan_fade;
                if (sa > 0.01f) {
                    RenderScanBoxes(dl, ds, ctx, sa);
                    RenderDropKeepStrip(dl, ds, ctx, sa);
                }
            }

            if (ctx.settings.show_minimap && ctx.tactical_map && !map_open && !ctx.menu_open) {
                const float msz = ImClamp(ctx.settings.minimap_size, 140.0f, 320.0f);
                const ImVec2 mpos(ds.x - msz - 16.0f, ds.y - msz - 16.0f);
                ctx.tactical_map->RenderMiniMap(dl, mpos, msz, hud_alpha * 0.92f,
                                                ctx.heists, ctx.markers, ctx.live_state.zone);
            }
        }
        ImGui::End();
    }

    if (map_open && ctx.tactical_map && ctx.db) {
        ctx.tactical_map->RenderOverlayModal(*ctx.db, ctx.heists, ctx.settings.language, ctx.map_overlay_open);
    }
}

void HudOverlay::RenderTopStatusCapsule(ImDrawList* dl, ImVec2 display_size, const HudContext& ctx, float alpha) {
    const Palette& p = Theme();

    struct Seg {
        const char* icon;
        std::string text;
        ImVec4 icon_col;
        ImVec4 text_col;
    };

    std::vector<Seg> segs;
    segs.reserve(7);

    // 0. Subtle INS · Menu hint anchor (always visible so player knows how to toggle menu!)
    segs.push_back({ ICON_FA_SLIDERS, I18n::T("hud.menu_hint"), p.accent, p.text_sec });

    // 1. Zone
    const char* zone_icon = (ctx.live_state.zone == NetworkZone::Prison) ? ICON_FA_HANDCUFFS
                          : (ctx.live_state.zone == NetworkZone::InBattle) ? ICON_FA_CROSSHAIRS
                          : ICON_FA_LOCATION_DOT;
    const ImVec4 zone_col = (ctx.live_state.zone == NetworkZone::Prison) ? p.crimson
                          : (ctx.live_state.zone == NetworkZone::InBattle) ? p.accent
                          : p.text_sec;
    segs.push_back({ zone_icon, I18n::T(NetworkZoneKey(ctx.live_state.zone)), zone_col, p.text });

    // 2. Non-idle life state
    if (ctx.live_state.life_state != PlayerLifeState::Idle) {
        const char* licon = ICON_FA_HEART_PULSE;
        ImVec4 lcol = p.slate_blue;
        if (ctx.live_state.life_state == PlayerLifeState::KnockedOut ||
            ctx.live_state.life_state == PlayerLifeState::Dead) {
            licon = ICON_FA_SKULL;
            lcol = p.crimson;
        } else if (ctx.live_state.life_state == PlayerLifeState::InVehicle) {
            licon = ICON_FA_CAR;
        } else if (ctx.live_state.life_state == PlayerLifeState::Swimming) {
            licon = ICON_FA_PERSON_SWIMMING;
        }
        segs.push_back({ licon, I18n::T(PlayerLifeStateKey(ctx.live_state.life_state)), lcol, lcol });
    }

    // 3. Ping + Region
    if (ctx.live_state.ping_ms > 0 || !ctx.live_state.region.empty()) {
        char pbuf[64];
        if (!ctx.live_state.region.empty() && ctx.live_state.ping_ms > 0) {
            std::snprintf(pbuf, sizeof(pbuf), "%s %dms", ctx.live_state.region.c_str(), ctx.live_state.ping_ms);
        } else if (ctx.live_state.ping_ms > 0) {
            std::snprintf(pbuf, sizeof(pbuf), "%dms", ctx.live_state.ping_ms);
        } else {
            std::snprintf(pbuf, sizeof(pbuf), "%s", ctx.live_state.region.c_str());
        }
        ImVec4 pcol = p.emerald;
        if (ctx.live_state.ping_ms >= 110) pcol = p.crimson;
        else if (ctx.live_state.ping_ms >= 65) pcol = p.amber;
        segs.push_back({ ICON_FA_SIGNAL, pbuf, pcol, p.text });
    }

    // 4. Active Run Duration
    if (ctx.live_state.active_run_sec > 0) {
        segs.push_back({ ICON_FA_STOPWATCH, FormatDuration(ctx.live_state.active_run_sec), p.accent, p.text });
    }

    // 5. Active Jail Countdown
    if (ctx.live_state.active_jail_sec > 0) {
        segs.push_back({ ICON_FA_HANDCUFFS, FormatDuration(ctx.live_state.active_jail_sec), p.crimson, p.crimson });
    }

    // 6. Most urgent active user timer
    const TimerEntry* urgent = nullptr;
    for (const auto& t : ctx.timers) {
        if (!t.active || t.remaining_sec <= 0) continue;
        if (!urgent || t.remaining_sec < urgent->remaining_sec) urgent = &t;
    }
    if (urgent) {
        std::string txt = urgent->label + " " + FormatDuration(urgent->remaining_sec);
        const ImVec4 tcol = (urgent->remaining_sec <= 30) ? p.amber : p.emerald;
        segs.push_back({ ICON_FA_CLOCK, txt, tcol, p.text });
    }

    ImFont* mf = Fonts().mono;
    if (mf) ImGui::PushFont(mf);

    const float pad_x = 12.0f;
    const float h = 26.0f;
    const float gap = 13.0f;
    const float icon_gap = 6.0f;
    float target_w = pad_x * 2.0f;
    for (size_t i = 0; i < segs.size(); ++i) {
        if (i > 0) target_w += gap;
        target_w += ImGui::CalcTextSize(segs[i].icon).x + icon_gap + ImGui::CalcTextSize(segs[i].text.c_str()).x;
    }

    const float w = SpringTo(HudKey("top_capsule_w"), target_w, 280.0f, 32.0f);
    const ImVec2 p0(std::floor((display_size.x - w) * 0.5f), 12.0f);
    const ImVec2 p1(p0.x + w, p0.y + h);
    const float r = h * 0.5f;

    SoftShadow(dl, p0, p1, r, ImVec4(0.0f, 0.0f, 0.0f, 0.35f * alpha), 7.0f, 6);
    dl->AddRectFilled(p0, p1, ColU32(p.base, 0.86f * alpha), r);
    dl->AddRect(p0, p1, ColU32(p.border_strong, 0.85f * alpha), r, 0, 1.0f);

    dl->PushClipRect(p0, p1, true);
    float x = p0.x + pad_x + (w - target_w) * 0.5f;
    const float cy = p0.y + h * 0.5f;
    for (size_t i = 0; i < segs.size(); ++i) {
        if (i > 0) {
            const float dx = x + gap * 0.5f;
            dl->AddLine(ImVec2(dx, p0.y + 6.0f), ImVec2(dx, p1.y - 6.0f), ColU32(p.border_strong, 0.7f * alpha), 1.0f);
            x += gap;
        }
        const ImVec2 isz = ImGui::CalcTextSize(segs[i].icon);
        const ImVec2 tsz = ImGui::CalcTextSize(segs[i].text.c_str());
        dl->AddText(ImVec2(x, std::floor(cy - isz.y * 0.5f)), ColU32(segs[i].icon_col, alpha), segs[i].icon);
        x += isz.x + icon_gap;
        dl->AddText(ImVec2(x, std::floor(cy - tsz.y * 0.5f)), ColU32(segs[i].text_col, alpha), segs[i].text.c_str());
        x += tsz.x;
    }
    dl->PopClipRect();

    if (mf) ImGui::PopFont();
}

void HudOverlay::RenderPinnedHeistChecklist(ImDrawList* dl, ImVec2 /*display_size*/, const HudContext& ctx, float alpha) {
    const Palette& p = Theme();

    // Collect up to 2 pinned heists
    std::vector<const Heist*> pinned;
    for (const auto& h : ctx.heists) {
        if (h.pinned) {
            pinned.push_back(&h);
            if (pinned.size() >= 2) break;
        }
    }
    if (pinned.empty()) return;

    float y = 52.0f;
    const float x = 16.0f;
    const float card_w = 258.0f;
    const float pad_x = 12.0f;
    const float pad_y = 9.0f;

    ImFont* med = Fonts().medium;
    ImFont* meta = Fonts().meta;

    for (const Heist* h : pinned) {
        struct CheckRow {
            std::string icon_slug;
            std::string fallback_slug;
            const char* fa_glyph;
            std::string label;
            ImVec4 tone;
        };
        std::vector<CheckRow> rows;
        if (h->drill_count > 0) {
            rows.push_back({ "drill_1", "drill", ICON_FA_SCREWDRIVER_WRENCH,
                             "x" + std::to_string(h->drill_count) + " " + I18n::T("heists.drill"), p.accent });
        }
        if (h->mini_drill_count > 0) {
            rows.push_back({ "mini_drill_1", "drill_1", ICON_FA_SCREWDRIVER_WRENCH,
                             "x" + std::to_string(h->mini_drill_count) + " " + I18n::T("heists.mini_drill"), p.accent });
        }
        if (h->usb_count > 0) {
            rows.push_back({ "usb_1_full", "usb_1_cumulative", ICON_FA_MICROCHIP,
                             "x" + std::to_string(h->usb_count) + " " + I18n::T("heists.usb_hack"), p.slate_blue });
        }
        for (const auto& req : h->requirements) {
            if (rows.size() >= 5) break;
            std::string lbl = (req.qty > 1 ? ("x" + std::to_string(req.qty) + " ") : "") + req.name;
            rows.push_back({ req.icon_slug, req.item_slug, ICON_FA_KEY, lbl, p.text });
        }

        const float row_h = 22.0f;
        const float header_h = 20.0f;
        const float meta_h = 16.0f;
        const float card_h = pad_y * 2.0f + header_h + 2.0f + meta_h +
                             (rows.empty() ? 0.0f : (6.0f + static_cast<float>(rows.size()) * row_h));

        const ImVec2 p0(x, y);
        const ImVec2 p1(x + card_w, y + card_h);

        SoftShadow(dl, p0, p1, Radius::Card, ImVec4(0.0f, 0.0f, 0.0f, 0.38f * alpha), 9.0f, 6);
        dl->AddRectFilled(p0, p1, ColU32(p.base, 0.86f * alpha), Radius::Card);
        dl->AddRect(p0, p1, ColU32(p.border_strong, 0.85f * alpha), Radius::Card, 0, 1.0f);
        AccentBar(dl, p0, p1, Radius::Card, 2.5f, p.accent, alpha);

        dl->PushClipRect(p0 + ImVec2(6, 2), p1 - ImVec2(6, 2), true);

        // Title + Payout
        float cy = p0.y + pad_y;
        if (med) ImGui::PushFont(med);
        dl->AddText(ImVec2(p0.x + pad_x, cy), ColU32(p.text, alpha), h->name.c_str());
        if (h->potential_value > 0) {
            const std::string pv = FormatMoney(h->potential_value);
            const ImVec2 psz = ImGui::CalcTextSize(pv.c_str());
            dl->AddText(ImVec2(p1.x - pad_x - psz.x, cy), ColU32(p.emerald, alpha), pv.c_str());
        }
        if (med) ImGui::PopFont();
        cy += header_h + 2.0f;

        // Open time + Security line
        if (meta) ImGui::PushFont(meta);
        char sec_buf[96];
        std::snprintf(sec_buf, sizeof(sec_buf), "%s %s   %s %s",
                      ICON_FA_CLOCK, h->open_seconds > 0 ? FormatDuration(h->open_seconds).c_str() : "-",
                      ICON_FA_SHIELD_HALVED, h->security_level.empty() ? "-" : h->security_level.c_str());
        dl->AddText(ImVec2(p0.x + pad_x, cy), ColU32(p.text_sec, alpha), sec_buf);
        cy += meta_h + 6.0f;

        // Checklist rows with real mini 18x18 icons
        for (const auto& r : rows) {
            const ImVec2 ip0(p0.x + pad_x, cy + 1.0f);
            const ImVec2 ip1 = ip0 + ImVec2(18.0f, 18.0f);
            dl->AddRectFilled(ip0, ip1, ColU32(p.surface, 0.90f * alpha), 3.0f);
            if (ctx.textures) {
                ctx.textures->DrawItemIcon(dl, ip0, ip1, r.icon_slug, r.fallback_slug,
                                           r.fa_glyph, ColU32(r.tone, alpha), 3.0f, alpha);
            } else {
                const ImVec2 gs = ImGui::CalcTextSize(r.fa_glyph);
                dl->AddText(ImVec2(ip0.x + (18.0f - gs.x) * 0.5f, ip0.y + (18.0f - gs.y) * 0.5f),
                            ColU32(r.tone, alpha), r.fa_glyph);
            }
            dl->AddText(ImVec2(ip1.x + 7.0f, cy + 3.0f), ColU32(r.tone, alpha), r.label.c_str());
            cy += row_h;
        }
        if (meta) ImGui::PopFont();

        dl->PopClipRect();
        y += card_h + 10.0f;
    }
}

void HudOverlay::RenderScanBoxes(ImDrawList* dl, ImVec2 display_size, const HudContext& ctx, float alpha) {
    const Palette& p = Theme();
    ImFont* mf = Fonts().meta;
    if (mf) ImGui::PushFont(mf);

    for (const auto& box : ctx.last_scan.boxes) {
        if (box.w < 8.0f || box.h < 8.0f) continue;

        float x = box.x;
        float y = box.y;
        float w = box.w;
        float h = box.h;
        if (w <= 1.01f && h <= 1.01f && x <= 1.01f && y <= 1.01f) {
            x *= display_size.x;
            y *= display_size.y;
            w *= display_size.x;
            h *= display_size.y;
        }

        const ImVec2 b0(std::floor(x), std::floor(y));
        const ImVec2 b1(std::floor(x + w), std::floor(y + h));
        const ImVec4 tone = PriorityColor(box.priority);

        dl->AddRectFilled(b0, b1, ColU32(tone, 0.08f * alpha), 4.0f);
        dl->AddRect(b0, b1, ColU32(tone, 0.92f * alpha), 4.0f, 0, 1.75f);

        const float tick = ImMin(10.0f, ImMin(w, h) * 0.25f);
        const ImU32 tcol = ColU32(tone, alpha);
        dl->AddLine(b0, ImVec2(b0.x + tick, b0.y), tcol, 2.5f);
        dl->AddLine(b0, ImVec2(b0.x, b0.y + tick), tcol, 2.5f);
        dl->AddLine(b1, ImVec2(b1.x - tick, b1.y), tcol, 2.5f);
        dl->AddLine(b1, ImVec2(b1.x, b1.y - tick), tcol, 2.5f);

        const std::string vps = FormatMoneyPerSlot(box.value_per_slot);
        const ImVec2 vsz = ImGui::CalcTextSize(vps.c_str());
        const ImVec2 pill0(b0.x + 3.0f, b0.y + 3.0f);
        const ImVec2 pill1(pill0.x + vsz.x + 10.0f, pill0.y + vsz.y + 4.0f);
        dl->AddRectFilled(pill0, pill1, ColU32(p.base, 0.90f * alpha), 3.0f);
        dl->AddRect(pill0, pill1, ColU32(tone, 0.65f * alpha), 3.0f, 0, 1.0f);
        dl->AddText(pill0 + ImVec2(5.0f, 2.0f), ColU32(p.text, alpha), vps.c_str());

        const char* tag_txt = !box.tag.empty() ? box.tag.c_str() : I18n::T(PriorityBadgeKey(box.priority));
        if (tag_txt && tag_txt[0] && w >= 66.0f && h >= 44.0f) {
            const ImVec2 tsz = ImGui::CalcTextSize(tag_txt);
            const ImVec2 tp1(b1.x - 3.0f, b1.y - 3.0f);
            const ImVec2 tp0(tp1.x - tsz.x - 10.0f, tp1.y - tsz.y - 4.0f);
            dl->AddRectFilled(tp0, tp1, ColU32(p.base, 0.90f * alpha), 3.0f);
            dl->AddText(tp0 + ImVec2(5.0f, 2.0f), ColU32(tone, alpha), tag_txt);
        }
    }

    if (mf) ImGui::PopFont();
}

void HudOverlay::RenderDropKeepStrip(ImDrawList* dl, ImVec2 display_size, const HudContext& ctx, float alpha) {
    const Palette& p = Theme();
    const auto& scan = ctx.last_scan;

    ImFont* med = Fonts().medium;
    ImFont* meta = Fonts().meta;

    const std::string total_val = FormatMoney(scan.total_estimated_value);
    char header_buf[128];
    std::snprintf(header_buf, sizeof(header_buf), "%s  %s: %s  |  %d %s  (%.0f ms)",
                  ICON_FA_SACK_DOLLAR,
                  I18n::T("scanner.est_value"),
                  total_val.c_str(),
                  static_cast<int>(scan.boxes.size()),
                  I18n::T("overview.items_loaded"),
                  scan.elapsed_ms);

    const std::string& summary = scan.drop_keep_summary;

    if (med) ImGui::PushFont(med);
    const ImVec2 hsz = ImGui::CalcTextSize(header_buf);
    if (med) ImGui::PopFont();

    ImVec2 ssz(0.0f, 0.0f);
    if (!summary.empty()) {
        if (meta) ImGui::PushFont(meta);
        ssz = ImGui::CalcTextSize(summary.c_str());
        if (meta) ImGui::PopFont();
    }

    const float pad_x = 16.0f;
    const float pad_y = 9.0f;
    const float box_w = ImClamp(ImMax(hsz.x, ssz.x) + pad_x * 2.0f + 8.0f, 280.0f, display_size.x * 0.72f);
    const float box_h = pad_y * 2.0f + hsz.y + (summary.empty() ? 0.0f : (4.0f + ssz.y));
    const ImVec2 p0(std::floor((display_size.x - box_w) * 0.5f), std::floor(display_size.y - box_h - 24.0f));
    const ImVec2 p1 = p0 + ImVec2(box_w, box_h);

    SoftShadow(dl, p0, p1, Radius::Card, ImVec4(0.0f, 0.0f, 0.0f, 0.42f * alpha), 10.0f, 7);
    dl->AddRectFilled(p0, p1, ColU32(p.base, 0.90f * alpha), Radius::Card);
    dl->AddRect(p0, p1, ColU32(p.border_strong, 0.85f * alpha), Radius::Card, 0, 1.0f);
    AccentBar(dl, p0, p1, Radius::Card, 3.0f, p.emerald, alpha);

    dl->PushClipRect(p0 + ImVec2(8, 2), p1 - ImVec2(8, 2), true);
    if (med) ImGui::PushFont(med);
    dl->AddText(ImVec2(p0.x + pad_x, p0.y + pad_y), ColU32(p.text, alpha), header_buf);
    if (med) ImGui::PopFont();

    if (!summary.empty()) {
        if (meta) ImGui::PushFont(meta);
        dl->AddText(ImVec2(p0.x + pad_x, p0.y + pad_y + hsz.y + 4.0f), ColU32(p.text_sec, alpha), summary.c_str());
        if (meta) ImGui::PopFont();
    }
    dl->PopClipRect();
}

} // namespace rr::ui
