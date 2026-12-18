#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "ui/tactical_map.h"
#include "ui/widgets.h"
#include "data/i18n.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace rr::ui {

namespace {

struct MapDef {
    const char* id;
    const char* i18n_key;
};

static const MapDef kMaps[] = {
    { "looty_bay",    "map.looty_bay" },
    { "sales_center", "map.sales_center" },
    { "lennys_motel", "map.lennys_motel" },
    { "prison",       "map.prison" },
};

static const char* kPinCategories[] = {
    "custom", "key_door", "safe", "atm", "buyer", "cargo"
};

ImVec4 CategoryColor(const std::string& cat) {
    const Palette& p = Theme();
    if (cat == "heist")    return p.accent;
    if (cat == "key_door") return p.slate_blue;
    if (cat == "safe")     return p.emerald;
    if (cat == "atm")      return Hex(0x8FB996);
    if (cat == "buyer")    return Hex(0xD48A4C);
    if (cat == "cargo")    return Hex(0x7FA8C9);
    return p.text;
}

const char* CategoryGlyph(const std::string& cat) {
    if (cat == "heist")    return ICON_FA_VAULT;
    if (cat == "key_door") return ICON_FA_KEY;
    if (cat == "safe")     return ICON_FA_LOCK;
    if (cat == "atm")      return ICON_FA_MONEY_BILL_WAVE;
    if (cat == "buyer")    return ICON_FA_USER_SECRET;
    if (cat == "cargo")    return ICON_FA_SHIP;
    return ICON_FA_MAP_PIN;
}

ImVec4 SecurityColor(const std::string& level) {
    const Palette& p = Theme();
    std::string low = level;
    std::transform(low.begin(), low.end(), low.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (low.find("high") != std::string::npos || low.find("max") != std::string::npos ||
        low.find("extreme") != std::string::npos || low.find("heavy") != std::string::npos) {
        return p.crimson;
    }
    if (low.find("med") != std::string::npos || low.find("mod") != std::string::npos) {
        return p.amber;
    }
    if (low.find("low") != std::string::npos || low.find("none") != std::string::npos) {
        return p.emerald;
    }
    return p.text_sec;
}

ImVec2 NormToScreen(ImVec2 norm, ImVec2 p0, ImVec2 size) {
    return ImVec2(p0.x + norm.x * size.x, p0.y + norm.y * size.y);
}

} // namespace

void TacticalMap::SetTextureCache(TextureCache* cache) {
    external_cache_ = cache;
}

void TacticalMap::SetDevice(ID3D11Device* device, const std::string& assets_root) {
    owned_cache_.Initialize(device, assets_root);
}

void TacticalMap::Shutdown() {
    owned_cache_.Shutdown();
    external_cache_ = nullptr;
}

void TacticalMap::SetActiveMap(const std::string& map_id) {
    if (active_map_id_ != map_id) {
        active_map_id_ = map_id;
        target_zoom_ = 1.05f;
        target_pan_ = ImVec2(0.0f, 0.0f);
    }
}

void TacticalMap::RefreshMarkers(Database& db) {
    markers_ = db.GetMapMarkers();
    markers_loaded_ = true;
}

ImVec2 TacticalMap::ComputeHeistNormPos(const Heist& heist, const std::vector<Heist>& all_heists) const {
    for (const auto& m : markers_) {
        if (m.linked_slug == heist.slug && m.map_id == active_map_id_) {
            return ImVec2(static_cast<float>(m.x_norm), static_cast<float>(m.y_norm));
        }
    }

    double min_lat = 1e18, max_lat = -1e18;
    double min_lng = 1e18, max_lng = -1e18;
    int valid_count = 0;
    for (const auto& h : all_heists) {
        if (std::abs(h.map_lat) > 1e-6 || std::abs(h.map_lng) > 1e-6) {
            min_lat = std::min(min_lat, h.map_lat);
            max_lat = std::max(max_lat, h.map_lat);
            min_lng = std::min(min_lng, h.map_lng);
            max_lng = std::max(max_lng, h.map_lng);
            ++valid_count;
        }
    }

    if (valid_count >= 2 && (max_lng - min_lng) > 1e-6 && (max_lat - min_lat) > 1e-6) {
        const float nx = static_cast<float>((heist.map_lng - min_lng) / (max_lng - min_lng));
        const float ny = 1.0f - static_cast<float>((heist.map_lat - min_lat) / (max_lat - min_lat));
        return ImVec2(0.08f + nx * 0.84f, 0.08f + ny * 0.84f);
    }

    const ImGuiID hash = ImHashStr(heist.slug.c_str());
    const float fx = 0.15f + static_cast<float>(hash & 0xFF) / 255.0f * 0.70f;
    const float fy = 0.15f + static_cast<float>((hash >> 8) & 0xFF) / 255.0f * 0.70f;
    return ImVec2(fx, fy);
}

void TacticalMap::FocusOnHeist(const std::string& heist_slug, const std::vector<Heist>& heists, Database* db) {
    if (db && !markers_loaded_) RefreshMarkers(*db);

    std::string target_map = "looty_bay";
    for (const auto& m : markers_) {
        if (m.linked_slug == heist_slug && !m.map_id.empty()) {
            target_map = m.map_id;
            break;
        }
    }
    active_map_id_ = target_map;
    layers_.heists = true;
    selected_heist_slug_ = heist_slug;
    selected_marker_id_ = -1;
    focus_pulse_timer_ = 1.4f;

    for (const auto& h : heists) {
        if (h.slug == heist_slug) {
            const ImVec2 norm = ComputeHeistNormPos(h, heists);
            target_zoom_ = 2.15f;
            target_pan_ = ImVec2(0.5f - norm.x, 0.5f - norm.y);
            if (ReduceMotion()) {
                zoom_ = target_zoom_;
                pan_ = target_pan_;
            }
            return;
        }
    }
}

void TacticalMap::FocusOnMarker(int marker_id, Database* db) {
    if (db) RefreshMarkers(*db);
    for (const auto& m : markers_) {
        if (m.id == marker_id) {
            active_map_id_ = m.map_id.empty() ? "looty_bay" : m.map_id;
            if (m.category == "heist") layers_.heists = true;
            else if (m.category == "key_door") layers_.key_door = true;
            else if (m.category == "safe") layers_.safe = true;
            else if (m.category == "atm") layers_.atm = true;
            else if (m.category == "buyer") layers_.buyer = true;
            else if (m.category == "cargo") layers_.cargo = true;
            else layers_.custom = true;

            selected_marker_id_ = marker_id;
            selected_heist_slug_.clear();
            target_zoom_ = 2.25f;
            target_pan_ = ImVec2(0.5f - static_cast<float>(m.x_norm), 0.5f - static_cast<float>(m.y_norm));
            focus_pulse_timer_ = 1.4f;
            if (ReduceMotion()) {
                zoom_ = target_zoom_;
                pan_ = target_pan_;
            }
            return;
        }
    }
}

void TacticalMap::FocusOnKeySlug(const std::string& item_slug, const std::vector<Heist>& heists, Database* db) {
    if (db && !markers_loaded_) RefreshMarkers(*db);

    for (const auto& m : markers_) {
        if (m.linked_slug == item_slug) {
            FocusOnMarker(m.id, nullptr);
            return;
        }
    }
    for (const auto& h : heists) {
        for (const auto& req : h.requirements) {
            if (req.item_slug == item_slug) {
                FocusOnHeist(h.slug, heists, nullptr);
                return;
            }
        }
    }
    active_map_id_ = "looty_bay";
    layers_.key_door = true;
    layers_.heists = true;
}

void TacticalMap::DrawProceduralMap(ImDrawList* dl, const std::string& map_id, ImVec2 p0, ImVec2 p1, float alpha) const {
    const ImVec2 sz = p1 - p0;
    const ImU32 water_deep = ColU32(Hex(0x0E1218), alpha);
    const ImU32 water_mid  = ColU32(Hex(0x121821), alpha);
    const ImU32 land_base  = ColU32(Hex(0x181B21), alpha);
    const ImU32 land_mid   = ColU32(Hex(0x1E222A), alpha);
    const ImU32 land_high  = ColU32(Hex(0x242933), alpha);
    const ImU32 coast_line = ColU32(Hex(0x363D4A), alpha);
    const ImU32 road_main  = ColU32(Hex(0x323743), alpha);
    const ImU32 road_sec   = ColU32(Hex(0x272B35), alpha);
    const ImU32 wall_col   = ColU32(Hex(0x454B59), alpha);
    const ImU32 label_col  = ColU32(Hex(0x6D7484), alpha * 0.85f);

    auto pt = [&](float nx, float ny) { return NormToScreen(ImVec2(nx, ny), p0, sz); };

    if (map_id == "looty_bay") {
        dl->AddRectFilled(p0, p1, water_deep);
        ImVec2 land[] = {
            pt(0.0f, 0.0f), pt(1.0f, 0.0f), pt(1.0f, 0.66f), pt(0.84f, 0.68f),
            pt(0.68f, 0.58f), pt(0.50f, 0.63f), pt(0.30f, 0.54f), pt(0.14f, 0.62f), pt(0.0f, 0.52f)
        };
        dl->AddConvexPolyFilled(land, 9, land_base);
        dl->AddPolyline(land + 2, 7, coast_line, ImDrawFlags_None, 2.0f);

        ImVec2 ridge1[] = { pt(0.08f, 0.08f), pt(0.46f, 0.06f), pt(0.52f, 0.24f), pt(0.34f, 0.34f), pt(0.10f, 0.28f) };
        dl->AddConvexPolyFilled(ridge1, 5, land_mid);
        ImVec2 hwy[] = { pt(0.02f, 0.42f), pt(0.24f, 0.44f), pt(0.52f, 0.48f), pt(0.76f, 0.46f), pt(0.98f, 0.50f) };
        dl->AddPolyline(hwy, 5, road_main, ImDrawFlags_None, 2.6f);
        ImVec2 north_rd[] = { pt(0.32f, 0.04f), pt(0.34f, 0.46f), pt(0.34f, 0.56f) };
        dl->AddPolyline(north_rd, 3, road_sec, ImDrawFlags_None, 1.8f);

        if (sz.x > 260.0f) {
            ImFont* mf = Fonts().meta;
            if (mf) ImGui::PushFont(mf);
            dl->AddText(pt(0.44f, 0.26f), label_col, "LOOTY BAY");
            if (mf) ImGui::PopFont();
        }
    } else if (map_id == "sales_center") {
        dl->AddRectFilled(p0, p1, land_base);
        dl->AddRectFilled(pt(0.12f, 0.14f), pt(0.88f, 0.84f), land_mid, 4.0f);
        dl->AddRect(pt(0.12f, 0.14f), pt(0.88f, 0.84f), wall_col, 4.0f, 0, 2.0f);
        dl->AddRectFilled(pt(0.34f, 0.30f), pt(0.66f, 0.66f), land_high, 3.0f);
        dl->AddRect(pt(0.34f, 0.30f), pt(0.66f, 0.66f), coast_line, 3.0f);
        if (sz.x > 260.0f) {
            ImFont* mf = Fonts().meta;
            if (mf) ImGui::PushFont(mf);
            dl->AddText(pt(0.42f, 0.46f), label_col, "SALES CENTER");
            if (mf) ImGui::PopFont();
        }
    } else if (map_id == "lennys_motel") {
        dl->AddRectFilled(p0, p1, land_base);
        dl->AddRectFilled(pt(0.0f, 0.82f), pt(1.0f, 0.94f), road_main);
        dl->AddRectFilled(pt(0.16f, 0.18f), pt(0.84f, 0.34f), land_high, 3.0f);
        dl->AddRectFilled(pt(0.16f, 0.34f), pt(0.32f, 0.72f), land_high, 3.0f);
        dl->AddRectFilled(pt(0.68f, 0.34f), pt(0.84f, 0.72f), land_high, 3.0f);
        dl->AddRectFilled(pt(0.43f, 0.47f), pt(0.57f, 0.60f), water_mid, 4.0f);
        if (sz.x > 260.0f) {
            ImFont* mf = Fonts().meta;
            if (mf) ImGui::PushFont(mf);
            dl->AddText(pt(0.41f, 0.24f), label_col, "LENNY'S MOTEL");
            if (mf) ImGui::PopFont();
        }
    } else {
        dl->AddRectFilled(p0, p1, land_base);
        dl->AddRectFilled(pt(0.10f, 0.12f), pt(0.90f, 0.88f), land_mid, 4.0f);
        dl->AddRect(pt(0.10f, 0.12f), pt(0.90f, 0.88f), wall_col, 4.0f, 0, 2.5f);
        dl->AddRectFilled(pt(0.18f, 0.20f), pt(0.44f, 0.46f), land_high, 2.0f);
        dl->AddRectFilled(pt(0.56f, 0.20f), pt(0.82f, 0.46f), land_high, 2.0f);
        if (sz.x > 260.0f) {
            ImFont* mf = Fonts().meta;
            if (mf) ImGui::PushFont(mf);
            dl->AddText(pt(0.45f, 0.65f), label_col, "PRISON");
            if (mf) ImGui::PopFont();
        }
    }
}

void TacticalMap::DrawPinIcon(ImDrawList* dl, ImVec2 center, const std::string& category,
                              bool selected, bool hovered, bool pinned, float scale) const {
    const Palette& p = Theme();
    const ImVec4 col = pinned ? p.emerald : CategoryColor(category);
    const float r = (selected ? 11.0f : (hovered ? 9.5f : 8.0f)) * scale;

    dl->AddCircleFilled(center, r + 2.5f, ColU32(p.base, 0.88f), 20);
    dl->AddCircleFilled(center, r, ColU32(selected ? col : p.elevated), 20);
    dl->AddCircle(center, r, ColU32(col), 20, selected ? 2.0f : 1.5f);

    ImFont* mf = Fonts().meta;
    if (mf) ImGui::PushFont(mf);
    const char* glyph = pinned ? ICON_FA_STAR : CategoryGlyph(category);
    const ImVec2 gs = ImGui::CalcTextSize(glyph);
    dl->AddText(ImVec2(std::floor(center.x - gs.x * 0.5f), std::floor(center.y - gs.y * 0.5f)),
                ColU32(selected ? p.on_accent : col), glyph);
    if (mf) ImGui::PopFont();
}

void TacticalMap::DrawMapCanvas(Database& db,
                                std::vector<Heist>& heists,
                                const std::string& lang,
                                ImVec2 canvas_size,
                                bool show_inspector,
                                const MapActions* actions) {
    const Palette& p = Theme();
    if (!markers_loaded_) RefreshMarkers(db);

    TextureCache* cache = ActiveCache();
    const CachedTexture* map_tex = cache ? cache->GetMapTexture(active_map_id_) : nullptr;

    const float dt = ImMin(ImGui::GetIO().DeltaTime, 1.0f / 20.0f);
    if (ReduceMotion()) {
        zoom_ = target_zoom_;
        pan_ = target_pan_;
        focus_pulse_timer_ = 0.0f;
    } else {
        const float k = 1.0f - std::exp(-14.0f * dt);
        zoom_ = ImLerp(zoom_, target_zoom_, k);
        pan_.x = ImLerp(pan_.x, target_pan_.x, k);
        pan_.y = ImLerp(pan_.y, target_pan_.y, k);
        if (focus_pulse_timer_ > 0.0f) focus_pulse_timer_ = ImMax(0.0f, focus_pulse_timer_ - dt);
    }

    const float inspector_w = show_inspector ? 255.0f : 0.0f;
    const float map_w = ImMax(220.0f, canvas_size.x - (show_inspector ? (inspector_w + Space::Row) : 0.0f));
    const float map_h = ImMax(200.0f, canvas_size.y);

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, Radius::Card);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, p.base);
    ImGui::PushStyleColor(ImGuiCol_Border, p.border);
    ImGui::BeginChild("##map_viewport", ImVec2(map_w, map_h), ImGuiChildFlags_Borders,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(2);

    const ImVec2 vp0 = ImGui::GetWindowPos();
    const ImVec2 vp_sz = ImGui::GetWindowSize();
    const ImVec2 vp1 = vp0 + vp_sz;
    ImDrawList* dl = ImGui::GetWindowDrawList();

    ImGui::SetCursorScreenPos(vp0);
    ImGui::InvisibleButton("##map_drag", vp_sz, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    const bool hovered = ImGui::IsItemHovered();
    const bool active = ImGui::IsItemActive();

    // Respect real texture aspect ratio if PNG is loaded
    float aspect = 1.0f;
    if (map_tex && map_tex->srv && map_tex->width > 0 && map_tex->height > 0) {
        aspect = static_cast<float>(map_tex->width) / static_cast<float>(map_tex->height);
    }
    const float base_h = ImMin(vp_sz.y, vp_sz.x / ImMax(0.25f, aspect));
    const float world_h = base_h * zoom_;
    const float world_w = world_h * aspect;
    const ImVec2 world_center = vp0 + vp_sz * 0.5f + ImVec2(pan_.x * world_w, pan_.y * world_h);
    const ImVec2 map_p0 = world_center - ImVec2(world_w * 0.5f, world_h * 0.5f);
    const ImVec2 map_p1 = world_center + ImVec2(world_w * 0.5f, world_h * 0.5f);

    if (hovered) {
        const float wheel = ImGui::GetIO().MouseWheel;
        if (std::abs(wheel) > 0.01f) {
            target_zoom_ = ImClamp(target_zoom_ * (wheel > 0.0f ? 1.18f : 0.85f), 0.70f, 4.5f);
        }
    }
    if (active && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 2.0f)) {
        const ImVec2 delta = ImGui::GetIO().MouseDelta;
        target_pan_.x = ImClamp(target_pan_.x + delta.x / ImMax(1.0f, world_w), -0.65f, 0.65f);
        target_pan_.y = ImClamp(target_pan_.y + delta.y / ImMax(1.0f, world_h), -0.65f, 0.65f);
        if (ReduceMotion()) pan_ = target_pan_;
    }

    dl->PushClipRect(vp0, vp1, true);
    if (map_tex && map_tex->srv) {
        dl->AddImage(reinterpret_cast<ImTextureID>(map_tex->srv), map_p0, map_p1);
    } else {
        DrawProceduralMap(dl, active_map_id_, map_p0, map_p1, 1.0f);
    }
    dl->AddRect(map_p0, map_p1, ColU32(p.border_strong, 0.7f), 2.0f, 0, 1.0f);

    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const bool left_clicked = hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
    const bool right_clicked = hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right);
    bool consumed_click = false;
    int right_clicked_user_marker = -1;
    const Heist* hovered_heist = nullptr;

    // 1. Render Heist pins
    if (layers_.heists && active_map_id_ == "looty_bay") {
        for (const auto& h : heists) {
            const ImVec2 norm = ComputeHeistNormPos(h, heists);
            const ImVec2 sc = map_p0 + ImVec2(norm.x * world_w, norm.y * world_h);
            if (sc.x < vp0.x - 20.0f || sc.x > vp1.x + 20.0f || sc.y < vp0.y - 20.0f || sc.y > vp1.y + 20.0f) {
                continue;
            }
            const bool is_sel = (selected_heist_slug_ == h.slug);
            const ImVec2 d = mouse - sc;
            const bool pin_hov = hovered && (d.x * d.x + d.y * d.y <= 14.0f * 14.0f);

            if (is_sel && focus_pulse_timer_ > 0.0f && !ReduceMotion()) {
                const float phase = 1.0f - (focus_pulse_timer_ / 1.4f);
                dl->AddCircle(sc, 11.0f + phase * 22.0f, ColU32(p.accent, (1.0f - phase) * 0.75f), 28, 2.0f);
            }

            DrawPinIcon(dl, sc, "heist", is_sel, pin_hov, h.pinned);

            if (pin_hov) hovered_heist = &h;

            if (is_sel || zoom_ >= 2.0f) {
                ImFont* mf = Fonts().meta;
                if (mf) ImGui::PushFont(mf);
                const ImVec2 ts = ImGui::CalcTextSize(h.name.c_str());
                const ImVec2 lp(sc.x - ts.x * 0.5f, sc.y + 12.0f);
                dl->AddRectFilled(lp - ImVec2(5, 2), lp + ts + ImVec2(5, 2), ColU32(p.base, 0.90f), 4.0f);
                dl->AddRect(lp - ImVec2(5, 2), lp + ts + ImVec2(5, 2), ColU32(is_sel ? p.accent : p.border, 0.9f), 4.0f);
                dl->AddText(lp, ColU32(is_sel ? p.accent : p.text), h.name.c_str());
                if (mf) ImGui::PopFont();
            }

            if (pin_hov && left_clicked && !consumed_click) {
                selected_heist_slug_ = h.slug;
                selected_marker_id_ = -1;
                consumed_click = true;
            }
        }
    }

    // 2. Render MapMarkers (keys/doors, safes, ATMs, buyers, cargo, custom)
    for (const auto& m : markers_) {
        if (m.map_id != active_map_id_ || m.category == "heist") continue;
        if (m.category == "key_door" && !layers_.key_door) continue;
        if (m.category == "safe" && !layers_.safe) continue;
        if (m.category == "atm" && !layers_.atm) continue;
        if (m.category == "buyer" && !layers_.buyer) continue;
        if (m.category == "cargo" && !layers_.cargo) continue;
        if (m.category == "custom" && !layers_.custom) continue;

        const ImVec2 sc = map_p0 + ImVec2(static_cast<float>(m.x_norm) * world_w, static_cast<float>(m.y_norm) * world_h);
        if (sc.x < vp0.x - 20.0f || sc.x > vp1.x + 20.0f || sc.y < vp0.y - 20.0f || sc.y > vp1.y + 20.0f) {
            continue;
        }
        const bool is_sel = (selected_marker_id_ == m.id);
        const ImVec2 d = mouse - sc;
        const bool pin_hov = hovered && (d.x * d.x + d.y * d.y <= 14.0f * 14.0f);
        DrawPinIcon(dl, sc, m.category, is_sel, pin_hov, false);

        const std::string& lbl = m.DisplayLabel(lang);
        if (pin_hov || is_sel || zoom_ >= 2.1f) {
            ImFont* mf = Fonts().meta;
            if (mf) ImGui::PushFont(mf);
            const ImVec2 ts = ImGui::CalcTextSize(lbl.c_str());
            const ImVec2 lp(sc.x - ts.x * 0.5f, sc.y + 12.0f);
            dl->AddRectFilled(lp - ImVec2(5, 2), lp + ts + ImVec2(5, 2), ColU32(p.base, 0.90f), 4.0f);
            dl->AddText(lp, ColU32(p.text), lbl.c_str());
            if (mf) ImGui::PopFont();
        }

        if (pin_hov && left_clicked && !consumed_click) {
            selected_marker_id_ = m.id;
            selected_heist_slug_.clear();
            consumed_click = true;
        }
        if (pin_hov && right_clicked && m.user_created) {
            right_clicked_user_marker = m.id;
        }
    }

    // Right-click custom pin create/delete
    if (right_clicked) {
        if (right_clicked_user_marker > 0) {
            db.DeleteMapMarker(right_clicked_user_marker);
            if (selected_marker_id_ == right_clicked_user_marker) selected_marker_id_ = -1;
            RefreshMarkers(db);
        } else {
            pending_pin_norm_ = ImVec2(
                ImSaturate((mouse.x - map_p0.x) / ImMax(1.0f, world_w)),
                ImSaturate((mouse.y - map_p0.y) / ImMax(1.0f, world_h)));
            new_pin_label_[0] = '\0';
            new_pin_notes_[0] = '\0';
            new_pin_category_idx_ = 0;
            pending_pin_popup_ = true;
            ImGui::OpenPopup("##add_map_pin_popup");
        }
    }

    // Compass rose
    {
        const ImVec2 cp(vp1.x - 24.0f, vp0.y + 24.0f);
        dl->AddCircleFilled(cp, 14.0f, ColU32(p.surface, 0.88f), 20);
        dl->AddCircle(cp, 14.0f, ColU32(p.border), 20, 1.0f);
        dl->AddTriangleFilled(cp + ImVec2(0, -9), cp + ImVec2(3.5f, -2), cp + ImVec2(-3.5f, -2), ColU32(p.accent));
        ImFont* mf = Fonts().meta;
        if (mf) ImGui::PushFont(mf);
        const ImVec2 ns = ImGui::CalcTextSize("N");
        dl->AddText(cp + ImVec2(-ns.x * 0.5f, 0.5f), ColU32(p.text_sec), "N");
        if (mf) ImGui::PopFont();
    }

    // Floating zoom bar
    {
        const ImVec2 bar_pos(vp0.x + 10.0f, vp1.y - 30.0f);
        ImFont* mf = Fonts().meta;
        if (mf) ImGui::PushFont(mf);
        char hint[160];
        std::snprintf(hint, sizeof(hint), "%s  |  %.0f%%", I18n::T("map.hint_right_click"), zoom_ * 100.0f);
        const ImVec2 hs = ImGui::CalcTextSize(hint);
        dl->AddRectFilled(bar_pos, bar_pos + ImVec2(hs.x + 14.0f, 20.0f), ColU32(p.surface, 0.90f), Radius::Inset);
        dl->AddRect(bar_pos, bar_pos + ImVec2(hs.x + 14.0f, 20.0f), ColU32(p.border), Radius::Inset);
        dl->AddText(bar_pos + ImVec2(7.0f, (20.0f - hs.y) * 0.5f), ColU32(p.text_sec), hint);
        if (mf) ImGui::PopFont();
    }

    dl->PopClipRect();

    // Rich hover tooltip card showing Heist drills, USBs, keys & payout right on the map!
    if (hovered_heist) {
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 8.0f));
        ImGui::PushStyleColor(ImGuiCol_PopupBg, WithAlpha(p.surface, 0.96f));
        ImGui::BeginTooltip();
        if (Fonts().medium) ImGui::PushFont(Fonts().medium);
        ImGui::TextUnformatted(hovered_heist->name.c_str());
        if (Fonts().medium) ImGui::PopFont();

        if (hovered_heist->potential_value > 0) {
            ImGui::SameLine(0.0f, 8.0f);
            ImGui::TextColored(p.emerald, "%s", FormatMoney(hovered_heist->potential_value).c_str());
        }

        ImGui::Spacing();
        if (hovered_heist->drill_count > 0 || hovered_heist->mini_drill_count > 0) {
            ImGui::TextColored(p.accent, "%s x%d %s", ICON_FA_SCREWDRIVER_WRENCH,
                               hovered_heist->drill_count + hovered_heist->mini_drill_count,
                               I18n::T("heists.drill"));
        }
        if (hovered_heist->usb_count > 0) {
            ImGui::TextColored(p.slate_blue, "%s x%d %s", ICON_FA_MICROCHIP,
                               hovered_heist->usb_count, I18n::T("heists.usb_hack"));
        }
        if (!hovered_heist->requirements.empty()) {
            for (size_t r = 0; r < std::min<size_t>(3, hovered_heist->requirements.size()); ++r) {
                const auto& req = hovered_heist->requirements[r];
                ImGui::TextColored(p.text_sec, "%s %dx %s", ICON_FA_KEY, std::max(1, req.qty), req.name.c_str());
            }
        }
        if (!hovered_heist->security_level.empty() || hovered_heist->open_seconds > 0) {
            ImGui::TextColored(p.text_dim, "%s %s  |  %s %s",
                               ICON_FA_CLOCK, FormatDuration(hovered_heist->open_seconds).c_str(),
                               ICON_FA_SHIELD_HALVED,
                               hovered_heist->security_level.empty() ? "-" : hovered_heist->security_level.c_str());
        }
        ImGui::EndTooltip();
        ImGui::PopStyleColor();
        ImGui::PopStyleVar();
    }

    // Add Custom Pin Popup
    if (ImGui::BeginPopup("##add_map_pin_popup")) {
        SectionEyebrow(I18n::T("map.add_pin_title"), ICON_FA_MAP_PIN);
        ImGui::Spacing();
        ImGui::SetNextItemWidth(200.0f);
        ImGui::InputTextWithHint("##pin_lbl", I18n::T("map.pin_label"), new_pin_label_, sizeof(new_pin_label_));
        ImGui::SetNextItemWidth(200.0f);
        ImGui::InputTextWithHint("##pin_note", I18n::T("map.pin_notes"), new_pin_notes_, sizeof(new_pin_notes_));
        const char* cat_labels[] = {
            I18n::T("map.layer.custom"), I18n::T("map.layer.key_door"), I18n::T("map.layer.safe"),
            I18n::T("map.layer.atm"), I18n::T("map.layer.buyer"), I18n::T("map.layer.cargo")
        };
        ImGui::SetNextItemWidth(200.0f);
        ImGui::Combo("##pin_cat", &new_pin_category_idx_, cat_labels, IM_ARRAYSIZE(cat_labels));
        ImGui::Spacing();
        if (StudioButton(I18n::T("map.save_pin"), ImVec2(96.0f, 26.0f), true)) {
            if (new_pin_label_[0] != '\0') {
                MapMarker nm;
                nm.map_id = active_map_id_;
                nm.category = kPinCategories[ImClamp(new_pin_category_idx_, 0, 5)];
                nm.label_en = new_pin_label_;
                nm.label_tr = new_pin_label_;
                nm.x_norm = pending_pin_norm_.x;
                nm.y_norm = pending_pin_norm_.y;
                nm.notes = new_pin_notes_;
                nm.user_created = true;
                const int new_id = db.AddMapMarker(nm);
                RefreshMarkers(db);
                if (new_id > 0) {
                    selected_marker_id_ = new_id;
                    selected_heist_slug_.clear();
                }
            }
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (StudioButton(I18n::T("map.cancel"), ImVec2(96.0f, 26.0f), false)) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    ImGui::EndChild();

    // Compact Right Inspector Card
    if (show_inspector) {
        ImGui::SameLine(0.0f, Space::Row);
        if (BeginCard("##map_inspector", I18n::T("items.details"), inspector_w, map_h)) {
            bool showed = false;
            if (!selected_heist_slug_.empty()) {
                for (auto& h : heists) {
                    if (h.slug == selected_heist_slug_) {
                        showed = true;
                        if (Fonts().medium) ImGui::PushFont(Fonts().medium);
                        ImGui::TextWrapped("%s", h.name.c_str());
                        if (Fonts().medium) ImGui::PopFont();
                        ImGui::Spacing();

                        if (h.potential_value > 0) {
                            StatusBadge(FormatMoney(h.potential_value).c_str(), p.emerald, ICON_FA_SACK_DOLLAR);
                            ImGui::SameLine();
                        }
                        if (!h.security_level.empty()) {
                            StatusBadge(h.security_level.c_str(), SecurityColor(h.security_level), ICON_FA_SHIELD_HALVED);
                        }
                        ImGui::Spacing();

                        // Pin to HUD button right on the map!
                        std::string pin_lbl = std::string(ICON_FA_STAR) + "  " +
                                              (h.pinned ? I18n::T("hud.unpin_from_hud") : I18n::T("hud.pin_to_hud"));
                        if (StudioButton(pin_lbl.c_str(), ImVec2(-1.0f, 28.0f), !h.pinned)) {
                            h.pinned = !h.pinned;
                            db.SetHeistPinned(h.slug, h.pinned);
                            if (actions && actions->on_pin_changed) actions->on_pin_changed(h.slug, h.pinned);
                        }
                        if (actions && actions->on_inspect_heist) {
                            ImGui::Spacing();
                            std::string bl_lbl = std::string(ICON_FA_VAULT) + "  " + I18n::T("nav.heists_hero");
                            if (StudioButton(bl_lbl.c_str(), ImVec2(-1.0f, 26.0f), false)) {
                                actions->on_inspect_heist(h.slug);
                            }
                        }

                        HairlineSeparator();
                        if (h.drill_count > 0 || h.mini_drill_count > 0) {
                            ImGui::TextColored(p.accent, "%s  %s: %d", ICON_FA_SCREWDRIVER_WRENCH,
                                               I18n::T("heists.drill"), h.drill_count + h.mini_drill_count);
                        }
                        if (h.usb_count > 0) {
                            ImGui::TextColored(p.slate_blue, "%s  %s: %d", ICON_FA_MICROCHIP,
                                               I18n::T("heists.usb_hack"), h.usb_count);
                        }
                        if (h.open_seconds > 0) {
                            ImGui::TextColored(p.text_sec, "%s  %s: %s", ICON_FA_CLOCK,
                                               I18n::T("heists.open_time"), FormatDuration(h.open_seconds).c_str());
                        }
                        if (h.camera_count > 0 || h.alarm_count > 0) {
                            ImGui::TextColored(p.text_sec, "%s  Cam %d / Alarm %d", ICON_FA_SHIELD_HALVED,
                                               h.camera_count, h.alarm_count);
                        }

                        if (!h.requirements.empty()) {
                            HairlineSeparator();
                            SectionEyebrow(I18n::T("heists.requirements"), ICON_FA_KEY);
                            for (const auto& req : h.requirements) {
                                const ImVec2 rpos = ImGui::GetCursorScreenPos();
                                ImGui::Dummy(ImVec2(20.0f, 20.0f));
                                if (cache) {
                                    cache->DrawItemIcon(ImGui::GetWindowDrawList(), rpos, rpos + ImVec2(20, 20),
                                                        req.icon_slug, req.item_slug, ICON_FA_KEY, ColU32(p.accent), 3.0f);
                                }
                                ImGui::SameLine(0.0f, 6.0f);
                                ImGui::TextWrapped("%dx %s", std::max(1, req.qty), req.name.c_str());
                            }
                        }
                        break;
                    }
                }
            } else if (selected_marker_id_ > 0) {
                for (const auto& m : markers_) {
                    if (m.id == selected_marker_id_) {
                        showed = true;
                        if (Fonts().medium) ImGui::PushFont(Fonts().medium);
                        ImGui::TextWrapped("%s", m.DisplayLabel(lang).c_str());
                        if (Fonts().medium) ImGui::PopFont();
                        ImGui::Spacing();
                        StatusBadge(m.category.c_str(), CategoryColor(m.category), CategoryGlyph(m.category));
                        if (!m.notes.empty()) {
                            HairlineSeparator();
                            ImGui::TextWrapped("%s", m.notes.c_str());
                        }
                        if (m.user_created) {
                            HairlineSeparator();
                            std::string del_lbl = std::string(ICON_FA_TRASH) + "  " + I18n::T("map.delete_pin");
                            if (StudioButton(del_lbl.c_str(), ImVec2(-1.0f, 26.0f), false)) {
                                db.DeleteMapMarker(m.id);
                                selected_marker_id_ = -1;
                                RefreshMarkers(db);
                            }
                        }
                        break;
                    }
                }
            }

            if (!showed) {
                ImGui::TextWrapped("%s", I18n::T("map.hint_right_click"));
                HairlineSeparator();
                SectionEyebrow(I18n::T("map.layers"));
                const char* cats[] = { "heist", "key_door", "safe", "atm", "buyer", "cargo", "custom" };
                const char* keys[] = {
                    "map.layer.heist", "map.layer.key_door", "map.layer.safe",
                    "map.layer.atm", "map.layer.buyer", "map.layer.cargo", "map.layer.custom"
                };
                for (int i = 0; i < 7; ++i) {
                    ImGui::TextColored(CategoryColor(cats[i]), "%s", CategoryGlyph(cats[i]));
                    ImGui::SameLine(26.0f);
                    ImGui::TextColored(p.text_sec, "%s", I18n::T(keys[i]));
                }
            }
        }
        EndCard();
    }
}

void TacticalMap::RenderEmbedded(Database& db,
                                 std::vector<Heist>& heists,
                                 const std::string& lang,
                                 ImVec2 size,
                                 bool* popout_requested,
                                 const MapActions* actions) {
    const Palette& p = Theme();

    int active_map_idx = 0;
    const char* map_labels[4];
    for (int i = 0; i < 4; ++i) {
        map_labels[i] = I18n::T(kMaps[i].i18n_key);
        if (active_map_id_ == kMaps[i].id) active_map_idx = i;
    }

    if (SegmentedTabs("##map_select", map_labels, 4, &active_map_idx)) {
        SetActiveMap(kMaps[active_map_idx].id);
    }

    ImGui::SameLine(0.0f, 8.0f);
    if (StudioButton(ICON_FA_PLUS "##zm_in", ImVec2(28.0f, 30.0f))) {
        target_zoom_ = ImClamp(target_zoom_ * 1.25f, 0.70f, 4.5f);
    }
    ImGui::SameLine(0.0f, 4.0f);
    if (StudioButton(ICON_FA_MINUS "##zm_out", ImVec2(28.0f, 30.0f))) {
        target_zoom_ = ImClamp(target_zoom_ * 0.80f, 0.70f, 4.5f);
    }
    ImGui::SameLine(0.0f, 4.0f);
    if (StudioButton(ICON_FA_ROTATE_LEFT "##zm_rst", ImVec2(28.0f, 30.0f))) {
        target_zoom_ = 1.05f;
        target_pan_ = ImVec2(0.0f, 0.0f);
    }
    if (popout_requested) {
        ImGui::SameLine(0.0f, 8.0f);
        std::string pop_lbl = std::string(ICON_FA_UP_RIGHT_FROM_SQUARE) + " " + I18n::T("map.popout");
        if (StudioButton(pop_lbl.c_str(), ImVec2(0.0f, 30.0f), *popout_requested)) {
            *popout_requested = !(*popout_requested);
        }
    }

    ImGui::Spacing();
    if (FilterPill(I18n::T("map.layer.heist"), layers_.heists, p.accent))          layers_.heists = !layers_.heists;
    ImGui::SameLine(0.0f, 5.0f);
    if (FilterPill(I18n::T("map.layer.key_door"), layers_.key_door, p.slate_blue)) layers_.key_door = !layers_.key_door;
    ImGui::SameLine(0.0f, 5.0f);
    if (FilterPill(I18n::T("map.layer.safe"), layers_.safe, p.emerald))            layers_.safe = !layers_.safe;
    ImGui::SameLine(0.0f, 5.0f);
    if (FilterPill(I18n::T("map.layer.atm"), layers_.atm, Hex(0x8FB996)))          layers_.atm = !layers_.atm;
    ImGui::SameLine(0.0f, 5.0f);
    if (FilterPill(I18n::T("map.layer.buyer"), layers_.buyer, Hex(0xD48A4C)))      layers_.buyer = !layers_.buyer;
    ImGui::SameLine(0.0f, 5.0f);
    if (FilterPill(I18n::T("map.layer.cargo"), layers_.cargo, Hex(0x7FA8C9)))      layers_.cargo = !layers_.cargo;
    ImGui::SameLine(0.0f, 5.0f);
    if (FilterPill(I18n::T("map.layer.custom"), layers_.custom, p.text))           layers_.custom = !layers_.custom;

    ImGui::Spacing();
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const ImVec2 canvas_sz(size.x > 0.0f ? size.x : avail.x,
                           size.y > 0.0f ? size.y : ImMax(220.0f, avail.y));
    DrawMapCanvas(db, heists, lang, canvas_sz, true, actions);
}

void TacticalMap::RenderOverlayModal(Database& db,
                                     std::vector<Heist>& heists,
                                     const std::string& lang,
                                     bool* open,
                                     const MapActions* actions) {
    if (!open || !(*open)) return;

    const Palette& p = Theme();
    const ImGuiIO& io = ImGui::GetIO();
    const ImVec2 win_sz(ImMin(io.DisplaySize.x * 0.80f, 1020.0f),
                        ImMin(io.DisplaySize.y * 0.78f, 660.0f));
    const ImVec2 win_pos((io.DisplaySize.x - win_sz.x) * 0.5f,
                         (io.DisplaySize.y - win_sz.y) * 0.5f);

    ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0, 0), io.DisplaySize, ColU32(p.base, 0.45f));

    ImGui::SetNextWindowPos(win_pos, ImGuiCond_Always);
    ImGui::SetNextWindowSize(win_sz, ImGuiCond_Always);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, WithAlpha(p.surface, 0.96f));
    ImGui::PushStyleColor(ImGuiCol_Border, p.border_strong);

    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                   ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                                   ImGuiWindowFlags_NoSavedSettings;
    if (ImGui::Begin("##tactical_map_overlay", open, flags)) {
        const ImVec2 wp = ImGui::GetWindowPos();
        const ImVec2 ws = ImGui::GetWindowSize();
        SoftShadow(ImGui::GetWindowDrawList(), wp, wp + ws, Radius::Window, ImVec4(0.0f, 0.0f, 0.0f, 0.45f), 16.0f, 8);

        if (Fonts().heading) ImGui::PushFont(Fonts().heading);
        ImGui::Text("%s  %s", ICON_FA_MAP_LOCATION_DOT, I18n::T("nav.map"));
        if (Fonts().heading) ImGui::PopFont();

        ImGui::SameLine(ws.x - 138.0f);
        HotkeyBadge("Alt+M / ESC");
        ImGui::SameLine(ws.x - 42.0f);
        if (StudioButton(ICON_FA_XMARK "##close_map_modal", ImVec2(28.0f, 26.0f))) {
            *open = false;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Escape)) *open = false;

        HairlineSeparator();
        RenderEmbedded(db, heists, lang, ImGui::GetContentRegionAvail(), nullptr, actions);
    }
    ImGui::End();
    ImGui::PopStyleColor(2);
}

void TacticalMap::RenderOverlayModal(Database& db,
                                     const std::vector<Heist>& heists,
                                     const std::string& lang,
                                     bool* open) {
    std::vector<Heist> copy = heists;
    RenderOverlayModal(db, copy, lang, open, nullptr);
}

void TacticalMap::RenderPopoutWindow(Database& db,
                                     std::vector<Heist>& heists,
                                     const std::string& lang,
                                     bool* open) {
    if (open && !(*open)) return;

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->Pos, ImGuiCond_Always);
    ImGui::SetNextWindowSize(vp->Size, ImGuiCond_Always);

    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                   ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                                   ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoSavedSettings;
    if (ImGui::Begin("##tactical_map_popout", open, flags)) {
        RenderEmbedded(db, heists, lang, ImGui::GetContentRegionAvail(), nullptr, nullptr);
    }
    ImGui::End();
}

void TacticalMap::RenderPopoutWindow(Database& db,
                                     const std::vector<Heist>& heists,
                                     const std::string& lang,
                                     bool* open) {
    std::vector<Heist> copy = heists;
    RenderPopoutWindow(db, copy, lang, open);
}

void TacticalMap::RenderMiniMap(ImDrawList* dl,
                                ImVec2 pos,
                                float size,
                                float alpha,
                                const std::vector<Heist>& heists,
                                const std::vector<MapMarker>& markers,
                                NetworkZone current_zone) const {
    if (!dl || size < 60.0f || alpha <= 0.01f) return;

    const Palette& p = Theme();
    const std::string zone_map = (current_zone == NetworkZone::Prison) ? "prison" : "looty_bay";
    const ImVec2 p0 = pos;
    const ImVec2 p1 = pos + ImVec2(size, size);

    SoftShadow(dl, p0, p1, Radius::Card, ImVec4(0.0f, 0.0f, 0.0f, 0.34f * alpha), 9.0f, 6);
    dl->AddRectFilled(p0, p1, ColU32(p.base, 0.85f * alpha), Radius::Card);
    dl->PushClipRect(p0 + ImVec2(2, 2), p1 - ImVec2(2, 2), true);

    TextureCache* cache = ActiveCache();
    const CachedTexture* map_tex = cache ? cache->GetMapTexture(zone_map) : nullptr;
    if (map_tex && map_tex->srv) {
        dl->AddImage(reinterpret_cast<ImTextureID>(map_tex->srv), p0, p1, ImVec2(0, 0), ImVec2(1, 1),
                     IM_COL32(255, 255, 255, static_cast<int>(225.0f * alpha)));
    } else {
        DrawProceduralMap(dl, zone_map, p0, p1, 0.86f * alpha);
    }

    if (zone_map == "looty_bay") {
        for (const auto& h : heists) {
            const ImVec2 norm = ComputeHeistNormPos(h, heists);
            const ImVec2 sc = p0 + ImVec2(norm.x * size, norm.y * size);
            dl->AddCircleFilled(sc, h.pinned ? 4.2f : 3.0f, ColU32(p.base, 0.90f * alpha), 12);
            dl->AddCircleFilled(sc, h.pinned ? 3.0f : 2.1f, ColU32(h.pinned ? p.emerald : p.accent, alpha), 12);
        }
    }

    for (const auto& m : markers) {
        if (m.map_id != zone_map || m.category == "heist") continue;
        const ImVec2 sc = p0 + ImVec2(static_cast<float>(m.x_norm) * size, static_cast<float>(m.y_norm) * size);
        dl->AddCircleFilled(sc, 2.5f, ColU32(CategoryColor(m.category), alpha), 10);
    }

    const float hdr_h = 20.0f;
    dl->AddRectFilled(p0, ImVec2(p1.x, p0.y + hdr_h), ColU32(p.base, 0.80f * alpha));
    ImFont* mf = Fonts().meta;
    if (mf) ImGui::PushFont(mf);
    const char* title = (zone_map == "prison") ? I18n::T("map.prison") : I18n::T("map.looty_bay");
    dl->AddText(p0 + ImVec2(8.0f, 3.0f), ColU32(p.text, alpha), title);
    const ImVec2 nsz = ImGui::CalcTextSize("N");
    dl->AddText(ImVec2(p1.x - nsz.x - 8.0f, p0.y + 3.0f), ColU32(p.accent, alpha), "N");
    if (mf) ImGui::PopFont();

    dl->PopClipRect();
    dl->AddRect(p0, p1, ColU32(p.border_strong, alpha), Radius::Card, 0, 1.0f);
}

} // namespace rr::ui
