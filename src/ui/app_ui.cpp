#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "ui/app_ui.h"
#include "ui/widgets.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

#ifdef _WIN32
#include <Windows.h>
#include <shellapi.h>
#endif

namespace rr::ui {

namespace {

bool ContainsCaseInsensitive(const std::string& haystack, const char* needle) {
    if (!needle || needle[0] == '\0') return true;
    const size_t nlen = std::strlen(needle);
    if (nlen > haystack.size()) return false;
    auto it = std::search(
        haystack.begin(), haystack.end(),
        needle, needle + nlen,
        [](char a, char b) {
            return std::tolower(static_cast<unsigned char>(a)) ==
                   std::tolower(static_cast<unsigned char>(b));
        });
    return it != haystack.end();
}

ImVec4 RarityColor(const std::string& rarity) {
    const Palette& p = Theme();
    std::string low = rarity;
    std::transform(low.begin(), low.end(), low.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (low.find("unique") != std::string::npos || low.find("legend") != std::string::npos ||
        low.find("mythic") != std::string::npos || low.find("epic") != std::string::npos) {
        return p.accent;
    }
    if (low.find("rare") != std::string::npos) return p.slate_blue;
    if (low.find("uncommon") != std::string::npos) return p.emerald;
    return p.text_sec;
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
    if (low.find("med") != std::string::npos || low.find("mod") != std::string::npos) return p.amber;
    if (low.find("low") != std::string::npos || low.find("none") != std::string::npos) return p.emerald;
    return p.text_sec;
}

const char* TranslateCategory(const std::string& cat) {
    if (cat.empty()) return I18n::T("items.category_all");
    const std::string key = "items.cat." + cat;
    if (I18n::Instance().HasKey(key)) return I18n::T(key);
    return cat.c_str();
}

const char* TranslateOutcome(const std::string& outcome) {
    const std::string key = "runs.outcome." + outcome;
    if (I18n::Instance().HasKey(key)) return I18n::T(key);
    return outcome.c_str();
}

ImVec4 OutcomeColor(const std::string& outcome) {
    const Palette& p = Theme();
    if (outcome == "Extracted") return p.emerald;
    if (outcome == "Dead" || outcome == "Arrested") return p.crimson;
    if (outcome == "InProgress") return p.accent;
    return p.text_sec;
}

void OpenLocalFile(const std::string& path) {
    if (path.empty()) return;
#ifdef _WIN32
    int wlen = MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, nullptr, 0);
    if (wlen > 0) {
        std::wstring wpath(static_cast<size_t>(wlen), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, wpath.data(), wlen);
        ShellExecuteW(nullptr, L"open", wpath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
#endif
}

// Draws a compact scannable requirement tile (Drill / USB / Key / Open Time / Security)
void DrawRequirementTile(ImDrawList* dl,
                         TextureCache& textures,
                         ImVec2 pos,
                         ImVec2 size,
                         const std::string& icon_slug,
                         const std::string& fallback_slug,
                         const char* fallback_fa,
                         const std::string& badge_val,
                         const std::string& title,
                         ImVec4 tone) {
    const Palette& p = Theme();
    const ImVec2 p1 = pos + size;
    dl->AddRectFilled(pos, p1, ColU32(p.inset), Radius::Button);
    dl->AddRect(pos, p1, ColU32(WithAlpha(tone, 0.42f)), Radius::Button, 0, 1.0f);

    // Top-left icon well (34x34)
    const ImVec2 ip0 = pos + ImVec2(8.0f, 8.0f);
    const ImVec2 ip1 = ip0 + ImVec2(34.0f, 34.0f);
    dl->AddRectFilled(ip0, ip1, ColU32(p.surface), 5.0f);
    textures.DrawItemIcon(dl, ip0, ip1, icon_slug, fallback_slug, fallback_fa, ColU32(tone), 4.0f);

    // Right of icon: big tabular count/metric value
    if (Fonts().heading) ImGui::PushFont(Fonts().heading);
    dl->AddText(ImVec2(ip1.x + 8.0f, ip0.y + 7.0f), ColU32(tone), badge_val.c_str());
    if (Fonts().heading) ImGui::PopFont();

    // Bottom label (clipped neatly to tile width)
    dl->PushClipRect(pos + ImVec2(6, 42), p1 - ImVec2(6, 4), true);
    if (Fonts().meta) ImGui::PushFont(Fonts().meta);
    dl->AddText(ImVec2(pos.x + 8.0f, pos.y + 47.0f), ColU32(p.text_sec), title.c_str());
    if (Fonts().meta) ImGui::PopFont();
    dl->PopClipRect();
}

} // namespace

void AppUI::Initialize(Database& db,
                       AppSettings& settings,
                       ID3D11Device* d3d_device,
                       const std::string& assets_root) {
    ReduceMotion() = settings.reduce_motion;
    I18n::Instance().SetLanguage(settings.language);
    textures_.Initialize(d3d_device, assets_root);
    tactical_map_.SetTextureCache(&textures_);
    ReloadData(db);

    std::snprintf(custom_log_path_buf_, sizeof(custom_log_path_buf_), "%s", settings.custom_log_path.c_str());
    log_path_initialized_ = true;
}

void AppUI::Shutdown() {
    tactical_map_.Shutdown();
    textures_.Shutdown();
}

void AppUI::ReloadData(Database& db) {
    if (!db.IsOpen()) return;
    items_           = db.GetAllItems();
    item_categories_ = db.GetItemCategories();
    item_rarities_   = db.GetItemRarities();
    weapons_         = db.GetAllWeapons();
    heists_          = db.GetAllHeists();
    collections_     = db.GetAllCollections();
    timers_          = db.GetAllTimers();
    runs_            = db.GetAllRuns(500);
    markers_         = db.GetMapMarkers();
    tactical_map_.RefreshMarkers(db);

    item_index_by_slug_.clear();
    item_index_by_slug_.reserve(items_.size());
    for (size_t i = 0; i < items_.size(); ++i) {
        item_index_by_slug_[items_[i].slug] = i;
    }

    if (selected_item_slug_.empty() && !items_.empty()) {
        selected_item_slug_ = items_.front().slug;
    }
    if (selected_heist_slug_.empty() && !heists_.empty()) {
        selected_heist_slug_ = heists_.front().slug;
    }
    if (!weapons_.empty()) {
        if (weapon_slot_idx_[0] < 0 || weapon_slot_idx_[0] >= static_cast<int>(weapons_.size())) weapon_slot_idx_[0] = 0;
        if (weapon_slot_idx_[1] < 0 || weapon_slot_idx_[1] >= static_cast<int>(weapons_.size())) {
            weapon_slot_idx_[1] = weapons_.size() > 1 ? 1 : 0;
        }
    }

    data_loaded_ = true;
}

const Item* AppUI::FindItemBySlug(const std::string& slug) const {
    auto it = item_index_by_slug_.find(slug);
    if (it != item_index_by_slug_.end() && it->second < items_.size()) {
        return &items_[it->second];
    }
    return nullptr;
}

void AppUI::AddQuickTimer(Database& db, const std::string& label, const std::string& category,
                          int duration_sec, int upgrade_level, bool auto_triggered) {
    TimerEntry t;
    t.label = label;
    t.category = category;
    t.duration_sec = std::max(10, duration_sec);
    t.remaining_sec = t.duration_sec;
    t.upgrade_level = upgrade_level;
    t.active = true;
    t.auto_triggered = auto_triggered;
    t.sound_enabled = custom_timer_sound_;
    t.id = db.UpsertTimer(t);
    timers_.push_back(t);
}

void AppUI::Tick(float dt_sec, Database& db, const GameLiveState& live_state, const AppCallbacks& callbacks) {
    // Reset hitch-free per-frame GPU texture decode budget
    textures_.BeginFrame(16);

    const bool in_prison = (live_state.zone == NetworkZone::Prison);
    if (in_prison && !prev_in_prison_) {
        bool already_has = false;
        for (const auto& t : timers_) {
            if (t.category == "prison" && t.auto_triggered && t.active) {
                already_has = true;
                break;
            }
        }
        if (!already_has) {
            const int sec = (live_state.active_jail_sec > 0) ? live_state.active_jail_sec : 300;
            AddQuickTimer(db, I18n::T("overview.jail_remaining"), "prison", sec, 0, true);
        }
    }
    prev_in_prison_ = in_prison;

    timer_accum_sec_ += dt_sec;
    if (timer_accum_sec_ < 1.0f) return;
    const int whole_sec = static_cast<int>(timer_accum_sec_);
    timer_accum_sec_ -= static_cast<float>(whole_sec);

    for (auto& t : timers_) {
        if (!t.active) continue;
        if (t.remaining_sec > 0) {
            t.remaining_sec = std::max(0, t.remaining_sec - whole_sec);
            if (t.remaining_sec == 0) {
                t.active = false;
                db.UpsertTimer(t);
                if (callbacks.on_timer_finished) callbacks.on_timer_finished(t);
            }
        }
    }
}

void AppUI::JumpToMapForKey(const std::string& item_slug, Database& db) {
    tactical_map_.FocusOnKeySlug(item_slug, heists_, &db);
    active_tab_ = NavTab::TacticalMap;
}

void AppUI::JumpToMapForHeist(const std::string& heist_slug, Database& db) {
    tactical_map_.FocusOnHeist(heist_slug, heists_, &db);
    active_tab_ = NavTab::TacticalMap;
}

void AppUI::Render(Database& db,
                   AppSettings& settings,
                   const GameLiveState& live_state,
                   const ScanResult& last_scan,
                   ApiSync* api_sync,
                   const AppCallbacks& callbacks,
                   bool* menu_open) {
    if (!data_loaded_ && db.IsOpen()) ReloadData(db);
    ReduceMotion() = settings.reduce_motion;

    const Palette& p = Theme();
    const ImGuiIO& io = ImGui::GetIO();
    const ImVec2 ds = io.DisplaySize;

    // Subtle dark matte scrim behind the floating in-game menu card
    ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0.0f, 0.0f), ds, ColU32(p.base, 0.42f));

    // Centered compact floating studio card (~940x590, clamped gracefully to smaller screens)
    const float card_w = ImClamp(ds.x - 48.0f, 680.0f, 956.0f);
    const float card_h = ImClamp(ds.y - 68.0f, 460.0f, 608.0f);
    const ImVec2 win_pos(std::floor((ds.x - card_w) * 0.5f), std::floor((ds.y - card_h) * 0.5f));

    ImGui::SetNextWindowPos(win_pos, ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(card_w, card_h), ImGuiCond_Always);

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, Radius::Window);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, WithAlpha(p.base, 0.97f));
    ImGui::PushStyleColor(ImGuiCol_Border, p.border_strong);

    const ImGuiWindowFlags root_flags =
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
        ImGuiWindowFlags_NoSavedSettings;

    if (ImGui::Begin("##robrun_floating_menu", menu_open, root_flags)) {
        ImGui::PopStyleColor(2);
        ImGui::PopStyleVar(3);

        const ImVec2 wp = ImGui::GetWindowPos();
        const ImVec2 ws = ImGui::GetWindowSize();
        SoftShadow(ImGui::GetWindowDrawList(), wp, wp + ws, Radius::Window, ImVec4(0.0f, 0.0f, 0.0f, 0.48f), 18.0f, 8);

        // 1. Slim Top Bar (Brand + 5 Tabs + Quick Scan + INS Close)
        RenderTopBar(live_state, callbacks, menu_open);

        // 2. Main Tab Body (reserves 26px for subtle footer)
        const float body_h = ImMax(120.0f, ImGui::GetContentRegionAvail().y - 26.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14.0f, 12.0f));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, p.base);
        ImGui::BeginChild("##menu_body", ImVec2(0.0f, body_h), ImGuiChildFlags_AlwaysUseWindowPadding);
        ImGui::PopStyleColor();
        ImGui::PopStyleVar();

        switch (active_tab_) {
            case NavTab::Heists:      RenderHeistsTab(db, settings); break;
            case NavTab::ItemsGear:   RenderItemsGearTab(db, settings); break;
            case NavTab::TacticalMap: RenderTacticalMapTab(db, settings, callbacks); break;
            case NavTab::Tools:       RenderToolsTab(db, settings, live_state, last_scan); break;
            case NavTab::Settings:    RenderSettingsTab(db, settings, api_sync, callbacks); break;
        }

        ImGui::EndChild();

        // 3. Subtle Bottom Footer Strip (MetaForge attribution + hotkey legend)
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float fy = wp.y + ws.y - 26.0f;
        dl->AddLine(ImVec2(wp.x, fy), ImVec2(wp.x + ws.x, fy), ColU32(p.border, 0.85f), 1.0f);
        dl->AddRectFilled(ImVec2(wp.x + 1.0f, fy + 1.0f), wp + ws - ImVec2(1.0f, 1.0f),
                          ColU32(p.surface, 0.95f), Radius::Window, ImDrawFlags_RoundCornersBottom);

        if (Fonts().meta) ImGui::PushFont(Fonts().meta);
        dl->AddText(ImVec2(wp.x + 14.0f, fy + 6.0f), ColU32(p.text_dim), I18n::T("app.attribution"));
        char foot_keys[128];
        std::snprintf(foot_keys, sizeof(foot_keys), "%s  |  %s  |  %s",
                      I18n::T("hud.menu_hint"),
                      settings.hotkey_scan.c_str(),
                      settings.hotkey_map.c_str());
        const ImVec2 fsz = ImGui::CalcTextSize(foot_keys);
        dl->AddText(ImVec2(wp.x + ws.x - fsz.x - 14.0f, fy + 6.0f), ColU32(p.text_dim), foot_keys);
        if (Fonts().meta) ImGui::PopFont();
    } else {
        ImGui::PopStyleColor(2);
        ImGui::PopStyleVar(3);
    }
    ImGui::End();
}

void AppUI::RenderTopBar(const GameLiveState& live_state, const AppCallbacks& callbacks, bool* menu_open) {
    const Palette& p = Theme();
    const float bar_h = 46.0f;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14.0f, 6.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, p.surface);
    ImGui::BeginChild("##top_bar", ImVec2(0.0f, bar_h), ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 wp = ImGui::GetWindowPos();
    const ImVec2 ws = ImGui::GetWindowSize();
    dl->AddLine(ImVec2(wp.x, wp.y + ws.y - 1.0f), ImVec2(wp.x + ws.x, wp.y + ws.y - 1.0f), ColU32(p.border), 1.0f);

    // Brand Wordmark
    ImGui::SetCursorPosY(11.0f);
    if (Fonts().wordmark) ImGui::PushFont(Fonts().wordmark);
    ImGui::PushStyleColor(ImGuiCol_Text, p.text);
    ImGui::TextUnformatted("ROBRUN");
    ImGui::PopStyleColor();
    if (Fonts().wordmark) ImGui::PopFont();

    // Live micro-status dot (green when ROB RUN running, muted dim when offline)
    ImGui::SameLine(0.0f, 8.0f);
    const ImVec2 dot_p = ImGui::GetCursorScreenPos() + ImVec2(4.0f, 10.0f);
    const ImVec4 dot_col = live_state.game_running
        ? (live_state.zone == NetworkZone::Prison ? p.crimson : p.emerald)
        : p.text_dim;
    dl->AddCircleFilled(dot_p, 4.0f, ColU32(dot_col), 12);
    if (ImGui::IsMouseHoveringRect(dot_p - ImVec2(8, 8), dot_p + ImVec2(8, 8))) {
        ImGui::BeginTooltip();
        ImGui::Text("%s (%dms)", I18n::T(NetworkZoneKey(live_state.zone)), live_state.ping_ms);
        ImGui::EndTooltip();
    }
    ImGui::Dummy(ImVec2(12.0f, 1.0f));

    // 5 Razor-Sharp Compact Tabs
    ImGui::SameLine(0.0f, 12.0f);
    ImGui::SetCursorPosY(6.0f);
    const TopTabDef tabs[5] = {
        { ICON_FA_VAULT,            I18n::T("nav.heists_hero") },
        { ICON_FA_BOXES_STACKED,    I18n::T("nav.gear") },
        { ICON_FA_MAP_LOCATION_DOT, I18n::T("nav.map") },
        { ICON_FA_SLIDERS,          I18n::T("nav.tools") },
        { ICON_FA_GEAR,             I18n::T("nav.settings") },
    };
    int cur = static_cast<int>(active_tab_);
    if (CompactTopTabs("##main_tabs", tabs, 5, &cur)) {
        active_tab_ = static_cast<NavTab>(cur);
    }

    // Right utility cluster: Quick Scan + INS Close Badge + X
    const float right_x = ws.x - 134.0f;
    ImGui::SameLine(right_x);
    ImGui::SetCursorPosY(9.0f);
    if (StudioButton(ICON_FA_MAGNIFYING_GLASS "##qscan", ImVec2(28.0f, 28.0f), false)) {
        if (callbacks.on_trigger_scan) callbacks.on_trigger_scan();
    }
    if (ImGui::IsItemHovered()) {
        ImGui::BeginTooltip();
        ImGui::Text("%s (Alt+F)", I18n::T("overview.action_scan"));
        ImGui::EndTooltip();
    }

    ImGui::SameLine(0.0f, 6.0f);
    if (StudioButton("INS##ins_close", ImVec2(48.0f, 28.0f), false)) {
        if (menu_open) *menu_open = false;
    }
    ImGui::SameLine(0.0f, 4.0f);
    if (StudioButton(ICON_FA_XMARK "##x_close", ImVec2(28.0f, 28.0f), false)) {
        if (menu_open) *menu_open = false;
    }

    ImGui::EndChild();
}

// ============================================================================
// TAB 1: HEISTS (THE HERO VISUAL BLUEPRINT TAB)
// ============================================================================
void AppUI::RenderHeistsTab(Database& db, const AppSettings& /*settings*/) {
    const Palette& p = Theme();

    const float total_w = ImGui::GetContentRegionAvail().x;
    const float total_h = ImGui::GetContentRegionAvail().y;
    const float list_w = 290.0f;
    const float detail_w = ImMax(360.0f, total_w - list_w - Space::Row);

    // ---- LEFT COMPACT VISUAL HEIST LIST ----
    ImGui::BeginGroup();
    SearchInput("##h_search", I18n::T("heists.search_placeholder"), heist_search_, sizeof(heist_search_), list_w);
    ImGui::Spacing();

    const char* tier_keys[] = {
        "heists.filter.all", "heists.filter.major", "heists.filter.stores", "heists.filter.mansions"
    };
    for (int i = 0; i < 4; ++i) {
        if (i > 0) ImGui::SameLine(0.0f, 4.0f);
        if (FilterPill(I18n::T(tier_keys[i]), heist_tier_filter_ == i, p.accent)) {
            heist_tier_filter_ = i;
        }
    }
    ImGui::Spacing();

    const float scroll_h = ImMax(140.0f, total_h - 68.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6.0f, 6.0f));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, p.surface);
    ImGui::BeginChild("##heist_list_scroll", ImVec2(list_w, scroll_h), ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();

    ImDrawList* ldl = ImGui::GetWindowDrawList();
    for (size_t i = 0; i < heists_.size(); ++i) {
        auto& h = heists_[i];

        if (heist_tier_filter_ == 1 && !(h.potential_value >= 50000 || ContainsCaseInsensitive(h.heist_type, "major") ||
                                         ContainsCaseInsensitive(h.name, "bank") || ContainsCaseInsensitive(h.name, "vault"))) {
            continue;
        }
        if (heist_tier_filter_ == 2 && !(ContainsCaseInsensitive(h.heist_type, "store") || ContainsCaseInsensitive(h.heist_type, "shop") ||
                                         ContainsCaseInsensitive(h.name, "store") || ContainsCaseInsensitive(h.name, "market") ||
                                         ContainsCaseInsensitive(h.name, "gas") || ContainsCaseInsensitive(h.name, "pawn"))) {
            continue;
        }
        if (heist_tier_filter_ == 3 && !(ContainsCaseInsensitive(h.heist_type, "mansion") || ContainsCaseInsensitive(h.heist_type, "house") ||
                                         ContainsCaseInsensitive(h.heist_type, "villa") || ContainsCaseInsensitive(h.heist_type, "home") ||
                                         ContainsCaseInsensitive(h.name, "mansion") || ContainsCaseInsensitive(h.name, "house") ||
                                         ContainsCaseInsensitive(h.name, "motel") || ContainsCaseInsensitive(h.name, "villa"))) {
            continue;
        }

        if (heist_search_[0] != '\0') {
            bool match = ContainsCaseInsensitive(h.name, heist_search_) ||
                         ContainsCaseInsensitive(h.heist_type, heist_search_) ||
                         ContainsCaseInsensitive(h.best_find, heist_search_);
            for (const auto& r : h.requirements) {
                if (ContainsCaseInsensitive(r.name, heist_search_)) { match = true; break; }
            }
            if (!match) continue;
        }

        const bool is_sel = (selected_heist_slug_ == h.slug);
        ImGui::PushID(static_cast<int>(i));
        const ImVec2 pos = ImGui::GetCursorScreenPos();
        const float rw = ImGui::GetContentRegionAvail().x;
        const float rh = 52.0f;
        const ImRect bb(pos, pos + ImVec2(rw, rh));
        const ImGuiID id = ImGui::GetID("##hrow");

        ImGui::ItemSize(bb);
        if (ImGui::ItemAdd(bb, id)) {
            bool hov = false, held = false;
            if (ImGui::ButtonBehavior(bb, id, &hov, &held)) {
                selected_heist_slug_ = h.slug;
            }
            const float t_hv = Anim(SubId(id, "hv"), hov, 18.0f);
            const ImVec4 bg = is_sel ? p.elevated_hi : ImLerp(p.inset, p.elevated, t_hv);
            ldl->AddRectFilled(bb.Min, bb.Max, ColU32(bg), 6.0f);
            ldl->AddRect(bb.Min, bb.Max, ColU32(is_sel ? p.accent : p.border), 6.0f);

            if (h.pinned) {
                AccentBar(ldl, bb.Min, bb.Max, 6.0f, 2.5f, p.emerald, 1.0f);
            } else if (is_sel) {
                AccentBar(ldl, bb.Min, bb.Max, 6.0f, 2.5f, p.accent, 1.0f);
            }

            // Real 36x36 icon of best find (or vault glyph fallback)
            const ImVec2 ip0 = bb.Min + ImVec2(8.0f, 8.0f);
            const ImVec2 ip1 = ip0 + ImVec2(36.0f, 36.0f);
            ldl->AddRectFilled(ip0, ip1, ColU32(p.surface), 5.0f);
            textures_.DrawItemIcon(ldl, ip0, ip1, h.best_find_icon, h.best_find_slug, ICON_FA_VAULT, ColU32(p.accent), 4.0f);

            // Title + right-aligned payout
            const float tx = ip1.x + 8.0f;
            if (Fonts().medium) ImGui::PushFont(Fonts().medium);
            const std::string pv = h.potential_value > 0 ? FormatMoney(h.potential_value) : "";
            const float pv_w = pv.empty() ? 0.0f : ImGui::CalcTextSize(pv.c_str()).x;
            ldl->PushClipRect(ImVec2(tx, bb.Min.y), ImVec2(bb.Max.x - pv_w - 14.0f, bb.Min.y + 26.0f), true);
            ldl->AddText(ImVec2(tx, bb.Min.y + 7.0f), ColU32(p.text), h.name.c_str());
            ldl->PopClipRect();
            if (!pv.empty()) {
                ldl->AddText(ImVec2(bb.Max.x - pv_w - 8.0f, bb.Min.y + 7.0f), ColU32(p.emerald), pv.c_str());
            }
            if (Fonts().medium) ImGui::PopFont();

            // Subline: concise drill / USB / key counts
            if (Fonts().meta) ImGui::PushFont(Fonts().meta);
            char sub[96];
            const int total_drills = h.drill_count + h.mini_drill_count;
            std::snprintf(sub, sizeof(sub), "%s%d  %s%d  %s%d  %s",
                          ICON_FA_SCREWDRIVER_WRENCH " ", total_drills,
                          ICON_FA_MICROCHIP " ", h.usb_count,
                          ICON_FA_KEY " ", static_cast<int>(h.requirements.size()),
                          h.pinned ? ICON_FA_STAR : "");
            ldl->AddText(ImVec2(tx, bb.Min.y + 29.0f), ColU32(p.text_sec), sub);
            if (Fonts().meta) ImGui::PopFont();
        }
        ImGui::PopID();
    }
    ImGui::EndChild();
    ImGui::EndGroup();

    // ---- RIGHT VISUAL HEIST LOADOUT & BLUEPRINT CARD ----
    ImGui::SameLine(0.0f, Space::Row);
    if (BeginCard("##heist_blueprint", nullptr, detail_w, total_h)) {
        Heist* sel = nullptr;
        for (auto& h : heists_) {
            if (h.slug == selected_heist_slug_) { sel = &h; break; }
        }
        if (!sel && !heists_.empty()) sel = &heists_.front();

        if (sel) {
            // Header row: Name + Badges + Action Buttons (Pin to HUD / Show on Map)
            if (Fonts().heading) ImGui::PushFont(Fonts().heading);
            ImGui::TextUnformatted(sel->name.c_str());
            if (Fonts().heading) ImGui::PopFont();

            if (!sel->heist_type.empty()) {
                StatusBadge(sel->heist_type.c_str(), p.accent, ICON_FA_VAULT);
                ImGui::SameLine(0.0f, 6.0f);
            }
            if (!sel->security_level.empty()) {
                StatusBadge(sel->security_level.c_str(), SecurityColor(sel->security_level), ICON_FA_SHIELD_HALVED);
                ImGui::SameLine(0.0f, 6.0f);
            }
            if (sel->potential_value > 0) {
                StatusBadge(FormatMoney(sel->potential_value).c_str(), p.emerald, ICON_FA_SACK_DOLLAR);
            }

            // Right-aligned primary action buttons
            ImGui::Spacing();
            std::string pin_lbl = std::string(ICON_FA_STAR) + "  " +
                                  (sel->pinned ? I18n::T("hud.unpin_from_hud") : I18n::T("hud.pin_to_hud"));
            if (StudioButton(pin_lbl.c_str(), ImVec2(178.0f, 30.0f), !sel->pinned)) {
                sel->pinned = !sel->pinned;
                db.SetHeistPinned(sel->slug, sel->pinned);
            }
            ImGui::SameLine(0.0f, 8.0f);
            std::string map_lbl = std::string(ICON_FA_MAP_LOCATION_DOT) + "  " + I18n::T("heists.jump_to_map");
            if (StudioButton(map_lbl.c_str(), ImVec2(156.0f, 30.0f), false)) {
                JumpToMapForHeist(sel->slug, db);
            }

            HairlineSeparator();

            // ---- BIG SCANNABLE VISUAL REQUIREMENT STRIP ----
            SectionEyebrow(I18n::T("heists.loadout_title"), ICON_FA_BRIEFCASE);
            ImGui::Dummy(ImVec2(0.0f, 2.0f));

            struct ReqCardData {
                std::string icon_slug;
                std::string fallback_slug;
                const char* fa_glyph;
                std::string value;
                std::string title;
                ImVec4 tone;
            };
            std::vector<ReqCardData> cards;

            if (sel->drill_count > 0) {
                cards.push_back({ "drill_1", "drill", ICON_FA_SCREWDRIVER_WRENCH,
                                  "x" + std::to_string(sel->drill_count), I18n::T("heists.drill"), p.accent });
            }
            if (sel->mini_drill_count > 0) {
                cards.push_back({ "mini_drill_1", "drill_1", ICON_FA_SCREWDRIVER_WRENCH,
                                  "x" + std::to_string(sel->mini_drill_count), I18n::T("heists.mini_drill"), p.accent });
            }
            if (sel->usb_count > 0) {
                cards.push_back({ "usb_1_full", "usb_1_cumulative", ICON_FA_MICROCHIP,
                                  "x" + std::to_string(sel->usb_count), I18n::T("heists.usb_hack"), p.slate_blue });
            }
            for (const auto& req : sel->requirements) {
                cards.push_back({ req.icon_slug, req.item_slug, ICON_FA_KEY,
                                  "x" + std::to_string(std::max(1, req.qty)), req.name, p.text });
            }
            if (sel->open_seconds > 0) {
                cards.push_back({ "", "", ICON_FA_CLOCK,
                                  FormatDuration(sel->open_seconds), I18n::T("heists.open_time"), p.text_sec });
            }
            if (sel->camera_count > 0 || sel->alarm_count > 0) {
                char sb[32];
                std::snprintf(sb, sizeof(sb), "%d / %d", sel->camera_count, sel->alarm_count);
                cards.push_back({ "", "", ICON_FA_SHIELD_HALVED,
                                  sb, I18n::T("heists.security"), SecurityColor(sel->security_level) });
            }

            if (cards.empty()) {
                ImGui::TextColored(p.emerald, "%s  %s", ICON_FA_CIRCLE_CHECK, I18n::T("heists.no_requirements"));
            } else {
                const float cw = 132.0f;
                const float ch = 68.0f;
                const float gap = 8.0f;
                const float avail_x = ImGui::GetContentRegionAvail().x;
                const int per_row = std::max(1, static_cast<int>((avail_x + gap) / (cw + gap)));
                ImDrawList* dl = ImGui::GetWindowDrawList();

                for (int idx = 0; idx < static_cast<int>(cards.size()); ++idx) {
                    if (idx % per_row != 0) ImGui::SameLine(0.0f, gap);
                    const ImVec2 pos = ImGui::GetCursorScreenPos();
                    ImGui::Dummy(ImVec2(cw, ch));
                    const auto& c = cards[idx];
                    DrawRequirementTile(dl, textures_, pos, ImVec2(cw, ch),
                                        c.icon_slug, c.fallback_slug, c.fa_glyph, c.value, c.title, c.tone);
                }
            }

            // Security / Drill / USB tactical notes
            if (!sel->security_summary.empty() || !sel->drill_info.empty() || !sel->usb_info.empty()) {
                ImGui::Spacing();
                if (!sel->security_summary.empty()) {
                    ImGui::TextColored(SecurityColor(sel->security_level), "%s ", ICON_FA_SHIELD_HALVED);
                    ImGui::SameLine();
                    ImGui::TextWrapped("%s", sel->security_summary.c_str());
                }
                if (!sel->drill_info.empty()) {
                    ImGui::TextColored(p.accent, "%s ", ICON_FA_SCREWDRIVER_WRENCH);
                    ImGui::SameLine();
                    ImGui::TextWrapped("%s", sel->drill_info.c_str());
                }
                if (!sel->usb_info.empty()) {
                    ImGui::TextColored(p.slate_blue, "%s ", ICON_FA_MICROCHIP);
                    ImGui::SameLine();
                    ImGui::TextWrapped("%s", sel->usb_info.c_str());
                }
            }

            // ---- SPOTS BREAKDOWN (Safes, Registers, Vaults) ----
            if (!sel->spots.empty()) {
                HairlineSeparator();
                SectionEyebrow(I18n::T("heists.spots_total"), ICON_FA_LOCK);
                for (const auto& sp : sel->spots) {
                    const ImVec2 spos = ImGui::GetCursorScreenPos();
                    ImGui::Dummy(ImVec2(18.0f, 18.0f));
                    textures_.DrawItemIcon(ImGui::GetWindowDrawList(), spos, spos + ImVec2(18, 18),
                                           sp.drill_icon_slug, "drill_1", ICON_FA_LOCK, ColU32(p.accent), 3.0f);
                    ImGui::SameLine(0.0f, 6.0f);
                    char sline[160];
                    if (sp.drill_sec > 0) {
                        std::snprintf(sline, sizeof(sline), "%s x%d  (%ds %s)",
                                      sp.spot_type.c_str(), std::max(1, sp.count), sp.drill_sec,
                                      sp.drill_item_name.empty() ? I18n::T("heists.drill") : sp.drill_item_name.c_str());
                    } else if (sp.unlock_sec > 0.1) {
                        std::snprintf(sline, sizeof(sline), "%s x%d  (%.0fs)", sp.spot_type.c_str(), std::max(1, sp.count), sp.unlock_sec);
                    } else {
                        std::snprintf(sline, sizeof(sline), "%s x%d", sp.spot_type.c_str(), std::max(1, sp.count));
                    }
                    ImGui::TextColored(p.text, "%s", sline);
                }
            }

            // ---- HOW TO GET GEAR / BARTER CHAIN ----
            if (!sel->requirements.empty()) {
                HairlineSeparator();
                SectionEyebrow(I18n::T("heists.how_to_get"), ICON_FA_KEY);
                for (const auto& req : sel->requirements) {
                    const ImVec2 ipos = ImGui::GetCursorScreenPos();
                    ImGui::Dummy(ImVec2(24.0f, 24.0f));
                    textures_.DrawItemIcon(ImGui::GetWindowDrawList(), ipos, ipos + ImVec2(24, 24),
                                           req.icon_slug, req.item_slug, ICON_FA_KEY, ColU32(p.accent), 4.0f);
                    ImGui::SameLine(0.0f, 8.0f);
                    ImGui::BeginGroup();
                    ImGui::Text("%dx %s", std::max(1, req.qty), req.name.c_str());
                    if (req.buy_price > 0) {
                        ImGui::SameLine(0.0f, 8.0f);
                        ImGui::TextColored(p.accent, "%s", FormatMoney(req.buy_price).c_str());
                    }
                    if (!req.barter_summary.empty()) {
                        ImGui::TextColored(p.slate_blue, "%s: %s", I18n::T("heists.barter"), req.barter_summary.c_str());
                    }
                    if (!req.purchase_source.empty()) {
                        ImGui::TextColored(p.text_sec, "%s", req.purchase_source.c_str());
                    }
                    if (!req.opens_summary.empty()) {
                        ImGui::TextColored(p.text_dim, "%s", req.opens_summary.c_str());
                    } else if (!req.why_text.empty()) {
                        ImGui::TextColored(p.text_dim, "%s", req.why_text.c_str());
                    }
                    ImGui::EndGroup();
                    ImGui::Dummy(ImVec2(0.0f, 3.0f));
                }
            }

            // ---- GUARANTEED & POSSIBLE LOOT STRIP (REAL ITEM ICONS!) ----
            if (!sel->guaranteed_loot.empty() || !sel->possible_loot.empty() || !sel->best_find.empty()) {
                HairlineSeparator();
                SectionEyebrow(I18n::T("heists.guaranteed_loot"), ICON_FA_SACK_DOLLAR);

                if (sel->guaranteed_cash_max > 0) {
                    ImGui::TextColored(p.emerald, "%s  %s: %s - %s", ICON_FA_MONEY_BILL_WAVE,
                                       I18n::T("heists.guaranteed_cash"),
                                       FormatMoney(sel->guaranteed_cash_min).c_str(),
                                       FormatMoney(sel->guaranteed_cash_max).c_str());
                }

                auto draw_loot_row = [&](const std::vector<HeistLootItem>& list, ImVec4 border_tone) {
                    const float tw = 165.0f;
                    const float th = 44.0f;
                    const float gap = 6.0f;
                    const float avail_x = ImGui::GetContentRegionAvail().x;
                    const int per_row = std::max(1, static_cast<int>((avail_x + gap) / (tw + gap)));
                    ImDrawList* dl = ImGui::GetWindowDrawList();

                    for (int idx = 0; idx < static_cast<int>(list.size()); ++idx) {
                        if (idx % per_row != 0) ImGui::SameLine(0.0f, gap);
                        const auto& li = list[idx];
                        const ImVec2 pos = ImGui::GetCursorScreenPos();
                        ImGui::Dummy(ImVec2(tw, th));
                        const ImVec2 p1 = pos + ImVec2(tw, th);
                        dl->AddRectFilled(pos, p1, ColU32(p.inset), 5.0f);
                        dl->AddRect(pos, p1, ColU32(WithAlpha(border_tone, 0.45f)), 5.0f);

                        const ImVec2 ip0 = pos + ImVec2(5.0f, 5.0f);
                        const ImVec2 ip1 = ip0 + ImVec2(34.0f, 34.0f);
                        dl->AddRectFilled(ip0, ip1, ColU32(p.surface), 4.0f);
                        textures_.DrawItemIcon(dl, ip0, ip1, li.icon_slug, li.item_slug, ICON_FA_COINS, ColU32(border_tone), 3.0f);

                        dl->PushClipRect(ImVec2(ip1.x + 6.0f, pos.y + 3.0f), p1 - ImVec2(5.0f, 3.0f), true);
                        if (Fonts().meta) ImGui::PushFont(Fonts().meta);
                        dl->AddText(ImVec2(ip1.x + 6.0f, pos.y + 6.0f), ColU32(p.text), li.name.c_str());
                        char sub[48];
                        if (li.sell_price > 0) {
                            std::snprintf(sub, sizeof(sub), "%s  (%d-%dx)", FormatMoney(li.sell_price).c_str(),
                                          std::max(1, li.min_qty), std::max(1, li.max_qty));
                        } else {
                            std::snprintf(sub, sizeof(sub), "%d-%dx", std::max(1, li.min_qty), std::max(1, li.max_qty));
                        }
                        dl->AddText(ImVec2(ip1.x + 6.0f, pos.y + 23.0f), ColU32(p.emerald), sub);
                        if (Fonts().meta) ImGui::PopFont();
                        dl->PopClipRect();
                    }
                };

                if (!sel->guaranteed_loot.empty()) {
                    ImGui::TextColored(p.accent, "%s", I18n::T("heists.guaranteed_loot"));
                    draw_loot_row(sel->guaranteed_loot, p.accent);
                    ImGui::Spacing();
                }
                if (!sel->possible_loot.empty()) {
                    ImGui::TextColored(p.text_sec, "%s", I18n::T("heists.possible_loot"));
                    draw_loot_row(sel->possible_loot, p.border_strong);
                }
            }
        }
    }
    EndCard();
}

// ============================================================================
// TAB 2: ITEMS & GEAR (Items Grid | Weapons Compare | Visual Collections)
// ============================================================================
void AppUI::RenderItemsGearTab(Database& db, const AppSettings& settings) {
    char sub_items[64], sub_wpns[64], sub_cols[64];
    std::snprintf(sub_items, sizeof(sub_items), "%s (%d)", I18n::T("overview.items_loaded"), static_cast<int>(items_.size()));
    std::snprintf(sub_wpns,  sizeof(sub_wpns),  "%s (%d)", I18n::T("overview.weapons_loaded"), static_cast<int>(weapons_.size()));
    std::snprintf(sub_cols,  sizeof(sub_cols),  "%s (%d)", I18n::T("overview.collections_loaded"), static_cast<int>(collections_.size()));

    const char* sub_labels[3] = { sub_items, sub_wpns, sub_cols };
    SegmentedTabs("##gear_sub", sub_labels, 3, &gear_subtab_);
    ImGui::Spacing();

    switch (gear_subtab_) {
        case 0: RenderItemsGridView(db, settings); break;
        case 1: RenderWeaponsCompareView(settings); break;
        case 2: RenderCollectionsVisualView(db, settings); break;
    }
}

void AppUI::RenderItemsGridView(Database& db, const AppSettings& settings) {
    const Palette& p = Theme();

    const float avail_w = ImGui::GetContentRegionAvail().x;
    SearchInput("##ig_search", I18n::T("items.search_placeholder"), item_search_, sizeof(item_search_), avail_w * 0.44f);
    ImGui::SameLine(0.0f, 10.0f);
    const char* sorts[4] = {
        I18n::T("items.sort_vps"), I18n::T("items.sort_sell"), I18n::T("items.sort_buy"), I18n::T("items.sort_size")
    };
    SegmentedTabs("##ig_sort", sorts, 4, &item_sort_idx_);
    ImGui::Spacing();

    // Compact category pills
    if (FilterPill(I18n::T("items.category_all"), item_category_idx_ == 0)) item_category_idx_ = 0;
    for (int i = 0; i < static_cast<int>(item_categories_.size()); ++i) {
        ImGui::SameLine(0.0f, 4.0f);
        if (ImGui::GetContentRegionAvail().x < 90.0f) ImGui::NewLine();
        if (FilterPill(TranslateCategory(item_categories_[i]), item_category_idx_ == i + 1)) {
            item_category_idx_ = i + 1;
        }
    }
    ImGui::Spacing();

    // Filter + Sort
    std::vector<const Item*> filtered;
    filtered.reserve(items_.size());
    const std::string active_cat = (item_category_idx_ > 0 && item_category_idx_ <= static_cast<int>(item_categories_.size()))
        ? item_categories_[item_category_idx_ - 1] : std::string();
    for (const auto& it : items_) {
        if (!active_cat.empty() && it.category != active_cat) continue;
        if (item_search_[0] &&
            !ContainsCaseInsensitive(it.name_en, item_search_) &&
            !ContainsCaseInsensitive(it.name_tr, item_search_) &&
            !ContainsCaseInsensitive(it.note_text, item_search_)) {
            continue;
        }
        filtered.push_back(&it);
    }
    std::sort(filtered.begin(), filtered.end(), [&](const Item* a, const Item* b) {
        switch (item_sort_idx_) {
            case 0: return a->value_per_slot > b->value_per_slot;
            case 1: return a->sell_price > b->sell_price;
            case 2: return a->buy_price > b->buy_price;
            case 3: return a->Slots() < b->Slots();
            default: return a->value_per_slot > b->value_per_slot;
        }
    });

    const float rem_h = ImMax(180.0f, ImGui::GetContentRegionAvail().y);
    const float insp_w = 272.0f;
    const float grid_w = ImMax(320.0f, ImGui::GetContentRegionAvail().x - insp_w - Space::Row);

    // Visual Icon Tile Grid (3 tiles per row, virtualized with ImGuiListClipper!)
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 8.0f));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, p.surface);
    ImGui::BeginChild("##items_visual_grid", ImVec2(grid_w, rem_h), ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();

    if (filtered.empty()) {
        ImGui::TextColored(p.text_sec, "%s", I18n::T("items.no_results"));
    } else {
        const int cols = 3;
        const float gap = 7.0f;
        const float tile_w = (ImGui::GetContentRegionAvail().x - gap * (cols - 1)) / static_cast<float>(cols);
        const float tile_h = 58.0f;
        const int rows = (static_cast<int>(filtered.size()) + cols - 1) / cols;

        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImGuiListClipper clipper;
        clipper.Begin(rows, tile_h + gap);
        while (clipper.Step()) {
            for (int r = clipper.DisplayStart; r < clipper.DisplayEnd; ++r) {
                for (int c = 0; c < cols; ++c) {
                    const int idx = r * cols + c;
                    if (idx >= static_cast<int>(filtered.size())) break;
                    if (c > 0) ImGui::SameLine(0.0f, gap);

                    const Item* it = filtered[idx];
                    const bool is_sel = (selected_item_slug_ == it->slug);
                    ImGui::PushID(idx);
                    const ImVec2 pos = ImGui::GetCursorScreenPos();
                    const ImRect bb(pos, pos + ImVec2(tile_w, tile_h));
                    const ImGuiID id = ImGui::GetID("##itile");

                    ImGui::ItemSize(bb);
                    if (ImGui::ItemAdd(bb, id)) {
                        bool hov = false, held = false;
                        if (ImGui::ButtonBehavior(bb, id, &hov, &held)) {
                            selected_item_slug_ = it->slug;
                        }
                        const float hv = Anim(SubId(id, "hv"), hov, 18.0f);
                        const ImVec4 bg = is_sel ? p.elevated_hi : ImLerp(p.inset, p.elevated, hv);
                        const ImVec4 rar_col = RarityColor(it->rarity);

                        dl->AddRectFilled(bb.Min, bb.Max, ColU32(bg), 6.0f);
                        dl->AddRect(bb.Min, bb.Max, ColU32(is_sel ? p.accent : p.border), 6.0f);
                        AccentBar(dl, bb.Min, bb.Max, 6.0f, 2.0f, rar_col, is_sel ? 1.0f : 0.75f);

                        // 42x42 real D3D11 item texture
                        const ImVec2 ip0 = bb.Min + ImVec2(7.0f, 8.0f);
                        const ImVec2 ip1 = ip0 + ImVec2(42.0f, 42.0f);
                        dl->AddRectFilled(ip0, ip1, ColU32(p.surface), 5.0f);
                        textures_.DrawItemIcon(dl, ip0, ip1, it->icon_slug, it->slug, ICON_FA_BOXES_STACKED, ColU32(rar_col), 4.0f);

                        const float tx = ip1.x + 7.0f;
                        dl->PushClipRect(ImVec2(tx, bb.Min.y + 4.0f), bb.Max - ImVec2(6.0f, 4.0f), true);
                        if (Fonts().medium) ImGui::PushFont(Fonts().medium);
                        dl->AddText(ImVec2(tx, bb.Min.y + 8.0f), ColU32(p.text), it->DisplayName(settings.language).c_str());
                        if (Fonts().medium) ImGui::PopFont();

                        if (Fonts().meta) ImGui::PushFont(Fonts().meta);
                        const ImVec4 vcol = (it->value_per_slot >= 5000.0) ? p.emerald
                                          : (it->value_per_slot >= 1500.0) ? p.accent : p.text_sec;
                        char sub[48];
                        std::snprintf(sub, sizeof(sub), "%s  (%dx%d)",
                                      FormatMoneyPerSlot(it->value_per_slot).c_str(), it->width, it->height);
                        dl->AddText(ImVec2(tx, bb.Min.y + 31.0f), ColU32(vcol), sub);
                        if (Fonts().meta) ImGui::PopFont();
                        dl->PopClipRect();
                    }
                    ImGui::PopID();
                }
            }
        }
    }
    ImGui::EndChild();

    // Right Compact Visual Inspector
    ImGui::SameLine(0.0f, Space::Row);
    if (BeginCard("##item_insp", I18n::T("items.details"), insp_w, rem_h)) {
        const Item* sel = FindItemBySlug(selected_item_slug_);
        if (!sel && !filtered.empty()) sel = filtered.front();
        if (sel) {
            const ImVec2 ip0 = ImGui::GetCursorScreenPos();
            const ImVec2 ip1 = ip0 + ImVec2(58.0f, 58.0f);
            ImGui::GetWindowDrawList()->AddRectFilled(ip0, ip1, ColU32(p.inset), 7.0f);
            ImGui::GetWindowDrawList()->AddRect(ip0, ip1, ColU32(RarityColor(sel->rarity)), 7.0f);
            textures_.DrawItemIcon(ImGui::GetWindowDrawList(), ip0, ip1, sel->icon_slug, sel->slug,
                                   ICON_FA_BOXES_STACKED, ColU32(RarityColor(sel->rarity)), 5.0f);
            ImGui::Dummy(ImVec2(58.0f, 58.0f));
            ImGui::SameLine(0.0f, 10.0f);
            ImGui::BeginGroup();
            if (Fonts().medium) ImGui::PushFont(Fonts().medium);
            ImGui::TextWrapped("%s", sel->DisplayName(settings.language).c_str());
            if (Fonts().medium) ImGui::PopFont();
            StatusBadge(TranslateCategory(sel->category), p.text_sec);
            if (!sel->rarity.empty()) {
                ImGui::SameLine(0.0f, 4.0f);
                StatusBadge(sel->rarity.c_str(), RarityColor(sel->rarity));
            }
            ImGui::EndGroup();

            HairlineSeparator();
            KpiMetric(I18n::T("items.col_vps"), FormatMoneyPerSlot(sel->value_per_slot).c_str(), nullptr,
                      sel->value_per_slot >= 5000.0 ? p.emerald : p.accent);
            ImGui::Spacing();
            ImGui::TextColored(p.text_sec, "%s: %dx%d  |  %s: %s",
                               I18n::T("items.col_size"), sel->width, sel->height,
                               I18n::T("items.col_sell"), sel->sell_price > 0 ? FormatMoney(sel->sell_price).c_str() : "-");
            if (sel->buy_price > 0) {
                ImGui::TextColored(p.text_sec, "%s: %s", I18n::T("items.col_buy"), FormatMoney(sel->buy_price).c_str());
            }
            if (!sel->description_text.empty()) {
                HairlineSeparator();
                ImGui::TextWrapped("%s", sel->description_text.c_str());
            }

            // Linked Heists / Key Map Jump
            std::vector<const Heist*> linked;
            for (const auto& h : heists_) {
                for (const auto& req : h.requirements) {
                    if (req.item_slug == sel->slug) { linked.push_back(&h); break; }
                }
            }
            const bool is_key = (sel->category == "keys-tools") || ContainsCaseInsensitive(sel->name_en, "key") || !linked.empty();
            if (is_key) {
                HairlineSeparator();
                StatusBadge(I18n::T("items.needed_for_heist"), p.slate_blue, ICON_FA_KEY);
                for (const auto* lh : linked) ImGui::BulletText("%s", lh->name.c_str());
                ImGui::Spacing();
                std::string mbtn = std::string(ICON_FA_MAP_LOCATION_DOT) + "  " + I18n::T("items.show_on_map");
                if (StudioButton(mbtn.c_str(), ImVec2(-1.0f, 30.0f), true)) {
                    JumpToMapForKey(sel->slug, db);
                }
            }
        }
    }
    EndCard();
}

void AppUI::RenderWeaponsCompareView(const AppSettings& /*settings*/) {
    const Palette& p = Theme();
    if (weapons_.empty()) {
        ImGui::TextColored(p.text_sec, "%s", I18n::T("items.no_results"));
        return;
    }

    // Top compact selector row
    const float w3 = (ImGui::GetContentRegionAvail().x - 24.0f) / 3.0f;
    for (int s = 0; s < 2; ++s) {
        if (s > 0) ImGui::SameLine(0.0f, 12.0f);
        ImGui::SetNextItemWidth(w3);
        char cid[24];
        std::snprintf(cid, sizeof(cid), "##wsel_%d", s);
        const char* prev = weapons_[ImClamp(weapon_slot_idx_[s], 0, static_cast<int>(weapons_.size()) - 1)].name.c_str();
        if (ImGui::BeginCombo(cid, prev)) {
            for (int i = 0; i < static_cast<int>(weapons_.size()); ++i) {
                if (ImGui::Selectable(weapons_[i].name.c_str(), weapon_slot_idx_[s] == i)) weapon_slot_idx_[s] = i;
            }
            ImGui::EndCombo();
        }
    }
    ImGui::SameLine(0.0f, 12.0f);
    ImGui::SetNextItemWidth(w3);
    ImGui::SliderFloat("##w_hp", &weapon_target_hp_, 50.0f, 200.0f, "%.0f HP");
    ImGui::Spacing();

    WeaponStats w0 = weapons_[ImClamp(weapon_slot_idx_[0], 0, static_cast<int>(weapons_.size()) - 1)];
    WeaponStats w1 = weapons_[ImClamp(weapon_slot_idx_[1], 0, static_cast<int>(weapons_.size()) - 1)];
    rr::calc::ComputeWeaponMetrics(w0, weapon_target_hp_);
    rr::calc::ComputeWeaponMetrics(w1, weapon_target_hp_);

    const WeaponStats pair[2] = { w0, w1 };
    const double max_dmg = std::max({ 1.0, w0.damage, w1.damage });
    const double max_rpm = std::max({ 100.0, w0.rpm, w1.rpm });
    const double max_dps_b = std::max({ 1.0, w0.dps_body, w1.dps_body });
    const double max_dps_h = std::max({ 1.0, w0.dps_head, w1.dps_head });
    const double max_ttk_b = std::max({ 0.2, w0.ttk_100_body, w1.ttk_100_body });
    const double max_ttk_h = std::max({ 0.2, w0.ttk_100_head, w1.ttk_100_head });
    const double best_ttk_b = std::min(w0.ttk_100_body > 0 ? w0.ttk_100_body : 99.0, w1.ttk_100_body > 0 ? w1.ttk_100_body : 99.0);
    const double max_rng = std::max({ 10.0, w0.range_m, w1.range_m });

    const float cw = (ImGui::GetContentRegionAvail().x - Space::Row) * 0.5f;
    for (int i = 0; i < 2; ++i) {
        if (i > 0) ImGui::SameLine(0.0f, Space::Row);
        const auto& w = pair[i];
        const bool faster = (w.ttk_100_body > 0.0 && std::abs(w.ttk_100_body - best_ttk_b) < 0.005);
        char cid[24];
        std::snprintf(cid, sizeof(cid), "##wcmp_%d", i);
        if (BeginCard(cid, nullptr, cw, 0.0f, faster ? p.emerald : ImVec4(0, 0, 0, 0))) {
            // Real weapon texture + title
            const ImVec2 ip0 = ImGui::GetCursorScreenPos();
            const ImVec2 ip1 = ip0 + ImVec2(64.0f, 42.0f);
            ImGui::GetWindowDrawList()->AddRectFilled(ip0, ip1, ColU32(p.inset), 5.0f);
            textures_.DrawItemIcon(ImGui::GetWindowDrawList(), ip0, ip1, w.icon_slug, w.slug, ICON_FA_GUN, ColU32(p.accent), 4.0f);
            ImGui::Dummy(ImVec2(64.0f, 42.0f));
            ImGui::SameLine(0.0f, 10.0f);
            ImGui::BeginGroup();
            if (Fonts().heading) ImGui::PushFont(Fonts().heading);
            ImGui::TextUnformatted(w.name.c_str());
            if (Fonts().heading) ImGui::PopFont();
            if (!w.weapon_class.empty()) {
                StatusBadge(w.weapon_class.c_str(), p.text_sec);
                ImGui::SameLine(0.0f, 4.0f);
            }
            if (faster) StatusBadge(I18n::T("weapons.faster"), p.emerald, ICON_FA_BOLT);
            ImGui::EndGroup();
            ImGui::Spacing();

            char b[32];
            std::snprintf(b, sizeof(b), "%.1f", w.damage);
            StatBar(I18n::T("weapons.damage"), static_cast<float>(w.damage), static_cast<float>(max_dmg), b, p.accent, 110.0f, 7.0f);
            std::snprintf(b, sizeof(b), "%.0f", w.rpm);
            StatBar(I18n::T("weapons.rpm"), static_cast<float>(w.rpm), static_cast<float>(max_rpm), b, p.slate_blue, 110.0f, 7.0f);
            std::snprintf(b, sizeof(b), "%.0f/s", w.dps_body);
            StatBar(I18n::T("weapons.dps_body"), static_cast<float>(w.dps_body), static_cast<float>(max_dps_b), b, p.emerald, 110.0f, 7.0f);
            std::snprintf(b, sizeof(b), "%.0f/s", w.dps_head);
            StatBar(I18n::T("weapons.dps_head"), static_cast<float>(w.dps_head), static_cast<float>(max_dps_h), b, p.accent, 110.0f, 7.0f);
            std::snprintf(b, sizeof(b), "%.2fs", w.ttk_100_body);
            StatBar(I18n::T("weapons.ttk_body"), static_cast<float>(w.ttk_100_body), static_cast<float>(max_ttk_b), b, faster ? p.emerald : p.text_sec, 110.0f, 7.0f);
            std::snprintf(b, sizeof(b), "%.2fs", w.ttk_100_head);
            StatBar(I18n::T("weapons.ttk_head"), static_cast<float>(w.ttk_100_head), static_cast<float>(max_ttk_h), b, p.accent, 110.0f, 7.0f);
            std::snprintf(b, sizeof(b), "%.0fm", w.range_m);
            StatBar(I18n::T("weapons.range"), static_cast<float>(w.range_m), static_cast<float>(max_rng), b, p.slate_blue, 110.0f, 7.0f);

            ImGui::TextColored(p.text_dim, "%s: %d  |  %s: %.2fs  |  %dx%d",
                               I18n::T("weapons.mag_size"), w.mag_size,
                               I18n::T("weapons.reload"), w.reload_s, w.width, w.height);
        }
        EndCard();
    }

    ImGui::Spacing();
    const float rem_h = ImMax(110.0f, ImGui::GetContentRegionAvail().y);
    if (BeginCard("##wpn_quick", nullptr, 0.0f, rem_h)) {
        const ImGuiTableFlags tf = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp;
        if (ImGui::BeginTable("##wpn_mini_tbl", 5, tf, ImGui::GetContentRegionAvail())) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn(I18n::T("items.col_name"), ImGuiTableColumnFlags_WidthStretch, 2.0f);
            ImGui::TableSetupColumn(I18n::T("weapons.damage"), ImGuiTableColumnFlags_WidthFixed, 68.0f);
            ImGui::TableSetupColumn(I18n::T("weapons.rpm"),    ImGuiTableColumnFlags_WidthFixed, 68.0f);
            ImGui::TableSetupColumn(I18n::T("weapons.dps_body"), ImGuiTableColumnFlags_WidthFixed, 76.0f);
            ImGui::TableSetupColumn(I18n::T("weapons.ttk_body"), ImGuiTableColumnFlags_WidthFixed, 76.0f);
            ImGui::TableHeadersRow();
            for (int i = 0; i < static_cast<int>(weapons_.size()); ++i) {
                const auto& w = weapons_[i];
                ImGui::TableNextRow();
                ImGui::PushID(i);
                ImGui::TableSetColumnIndex(0);
                if (ImGui::Selectable(w.name.c_str(), weapon_slot_idx_[0] == i || weapon_slot_idx_[1] == i,
                                      ImGuiSelectableFlags_SpanAllColumns)) {
                    weapon_slot_idx_[1] = weapon_slot_idx_[0];
                    weapon_slot_idx_[0] = i;
                }
                ImGui::TableSetColumnIndex(1); ImGui::Text("%.1f", w.damage);
                ImGui::TableSetColumnIndex(2); ImGui::Text("%.0f", w.rpm);
                ImGui::TableSetColumnIndex(3); ImGui::TextColored(p.emerald, "%.0f", w.dps_body);
                ImGui::TableSetColumnIndex(4); ImGui::Text("%.2fs", w.ttk_100_body);
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
    }
    EndCard();
}

void AppUI::RenderCollectionsVisualView(Database& db, const AppSettings& settings) {
    const Palette& p = Theme();

    int done = 0;
    int pending_val = 0;
    for (const auto& s : collections_) {
        if (s.IsComplete()) ++done;
        else pending_val += s.payout_value;
    }

    // Compact filter bar
    if (FilterPill(I18n::T("collections.tier_all"), collection_tier_filter_ == 0)) collection_tier_filter_ = 0;
    ImGui::SameLine(0.0f, 5.0f);
    if (FilterPill(I18n::T("collections.tier_basic"), collection_tier_filter_ == 1, p.emerald)) collection_tier_filter_ = 1;
    ImGui::SameLine(0.0f, 5.0f);
    if (FilterPill(I18n::T("collections.tier_rare"), collection_tier_filter_ == 2, p.slate_blue)) collection_tier_filter_ = 2;
    ImGui::SameLine(0.0f, 5.0f);
    if (FilterPill(I18n::T("collections.tier_unique"), collection_tier_filter_ == 3, p.accent)) collection_tier_filter_ = 3;

    ImGui::SameLine(0.0f, 12.0f);
    SearchInput("##col_s", I18n::T("items.search_placeholder"), collection_search_, sizeof(collection_search_), 210.0f);
    ImGui::SameLine(0.0f, 10.0f);
    char kpi_txt[64];
    std::snprintf(kpi_txt, sizeof(kpi_txt), "%d/%d  (%s)", done, static_cast<int>(collections_.size()), FormatMoney(pending_val).c_str());
    StatusBadge(kpi_txt, p.accent, ICON_FA_LAYER_GROUP);
    ImGui::Spacing();

    ImGui::BeginChild("##col_visual_scroll", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None);
    const float cw = (ImGui::GetContentRegionAvail().x - Space::Row) * 0.5f;
    int vis = 0;

    for (auto& set : collections_) {
        if (collection_tier_filter_ == 1 && !ContainsCaseInsensitive(set.crate_tier, "basic")) continue;
        if (collection_tier_filter_ == 2 && !ContainsCaseInsensitive(set.crate_tier, "rare")) continue;
        if (collection_tier_filter_ == 3 && !ContainsCaseInsensitive(set.crate_tier, "unique")) continue;
        if (collection_search_[0]) {
            bool ok = ContainsCaseInsensitive(set.name_en, collection_search_) ||
                      ContainsCaseInsensitive(set.name_tr, collection_search_);
            for (const auto& req : set.items) {
                if (ContainsCaseInsensitive(req.item_name, collection_search_)) { ok = true; break; }
            }
            if (!ok) continue;
        }

        if (vis % 2 == 1) ImGui::SameLine(0.0f, Space::Row);
        ++vis;

        const ImVec4 tier_col = ContainsCaseInsensitive(set.crate_tier, "unique") ? p.accent
                              : ContainsCaseInsensitive(set.crate_tier, "rare") ? p.slate_blue : p.emerald;
        char cid[32];
        std::snprintf(cid, sizeof(cid), "##vcset_%d", set.id);
        if (BeginCard(cid, nullptr, cw, 0.0f, set.IsComplete() ? p.emerald : ImVec4(0, 0, 0, 0))) {
            if (Fonts().medium) ImGui::PushFont(Fonts().medium);
            ImGui::TextUnformatted(set.DisplayName(settings.language).c_str());
            if (Fonts().medium) ImGui::PopFont();
            ImGui::SameLine(ImGui::GetContentRegionMax().x - 95.0f);
            StatusBadge(FormatMoney(set.payout_value).c_str(), tier_col);

            char pbuf[24];
            std::snprintf(pbuf, sizeof(pbuf), "%d/%d", set.TotalOwned(), set.TotalRequired());
            StatBar(set.crate_tier.c_str(), set.CompletionRatio(), 1.0f, pbuf,
                    set.IsComplete() ? p.emerald : tier_col, 64.0f, 5.0f);
            ImGui::Spacing();

            // Clickable real item icon tiles (dimmed when missing, gold/emerald-ringed when owned!)
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const float tile = 46.0f;
            const float gap = 6.0f;
            const int per_row = std::max(1, static_cast<int>((ImGui::GetContentRegionAvail().x + gap) / (tile + gap)));
            for (int k = 0; k < static_cast<int>(set.items.size()); ++k) {
                auto& req = set.items[k];
                if (k % per_row != 0) ImGui::SameLine(0.0f, gap);
                ImGui::PushID(k);
                const ImVec2 pos = ImGui::GetCursorScreenPos();
                const ImRect bb(pos, pos + ImVec2(tile, tile));
                const ImGuiID id = ImGui::GetID("##cicon");
                ImGui::ItemSize(bb);
                if (ImGui::ItemAdd(bb, id)) {
                    bool hov = false, held = false;
                    const bool lclick = ImGui::ButtonBehavior(bb, id, &hov, &held);
                    const bool rclick = hov && ImGui::IsMouseClicked(ImGuiMouseButton_Right);
                    if (lclick) {
                        req.owned_qty = (req.owned_qty < req.required_qty) ? (req.owned_qty + 1) : 0;
                        db.UpdateCollectionProgress(set.id, req.item_slug, req.owned_qty);
                    } else if (rclick) {
                        req.owned_qty = std::max(0, req.owned_qty - 1);
                        db.UpdateCollectionProgress(set.id, req.item_slug, req.owned_qty);
                    }

                    const bool sat = req.IsSatisfied();
                    dl->AddRectFilled(bb.Min, bb.Max, ColU32(sat ? p.elevated : p.inset), 6.0f);
                    dl->AddRect(bb.Min, bb.Max, ColU32(sat ? p.accent : (hov ? p.border_strong : p.border)), 6.0f, 0, sat ? 1.6f : 1.0f);
                    textures_.DrawItemIcon(dl, bb.Min + ImVec2(3, 3), bb.Max - ImVec2(3, 3),
                                           req.icon_slug, req.item_slug, ICON_FA_TAG,
                                           ColU32(sat ? p.accent : p.text_dim), 4.0f, sat ? 1.0f : 0.42f);

                    // Corner qty pill
                    if (Fonts().meta) ImGui::PushFont(Fonts().meta);
                    char qb[16];
                    std::snprintf(qb, sizeof(qb), "%d/%d", req.owned_qty, req.required_qty);
                    const ImVec2 qsz = ImGui::CalcTextSize(qb);
                    const ImVec2 qp0(bb.Max.x - qsz.x - 6.0f, bb.Max.y - qsz.y - 2.0f);
                    dl->AddRectFilled(qp0, bb.Max, ColU32(p.base, 0.88f), 3.0f);
                    dl->AddText(qp0 + ImVec2(3.0f, 1.0f), ColU32(sat ? p.emerald : p.text_sec), qb);
                    if (Fonts().meta) ImGui::PopFont();

                    if (hov) {
                        ImGui::BeginTooltip();
                        ImGui::Text("%s (%d/%d)", req.item_name.c_str(), req.owned_qty, req.required_qty);
                        ImGui::EndTooltip();
                    }
                }
                ImGui::PopID();
            }
        }
        EndCard();
    }
    ImGui::EndChild();
}

// ============================================================================
// TAB 3: TACTICAL MAP
// ============================================================================
void AppUI::RenderTacticalMapTab(Database& db, AppSettings& settings, const AppCallbacks& callbacks) {
    TacticalMap::MapActions map_actions;
    map_actions.on_inspect_heist = [this](const std::string& slug) {
        selected_heist_slug_ = slug;
        active_tab_ = NavTab::Heists;
    };

    const bool prev_pop = settings.popout_map_window;
    tactical_map_.RenderEmbedded(db, heists_, settings.language, ImGui::GetContentRegionAvail(),
                                 &settings.popout_map_window, &map_actions);
    if (settings.popout_map_window != prev_pop) {
        db.SaveSettings(settings);
        if (callbacks.on_settings_changed) callbacks.on_settings_changed(settings);
    }
}

// ============================================================================
// TAB 4: TOOLS (Timers | Calculators | Run History)
// ============================================================================
void AppUI::RenderToolsTab(Database& db, const AppSettings& settings,
                           const GameLiveState& live_state, const ScanResult& last_scan) {
    const char* sub[3] = {
        I18n::T("tools.subtab_timers"), I18n::T("tools.subtab_calcs"), I18n::T("tools.subtab_runs")
    };
    SegmentedTabs("##tools_sub", sub, 3, &tools_subtab_);
    ImGui::Spacing();

    switch (tools_subtab_) {
        case 0: RenderTimersView(db, live_state, last_scan); break;
        case 1: RenderCalculatorsView(db); break;
        case 2: RenderRunHistoryView(settings); break;
    }
}

void AppUI::RenderTimersView(Database& db, const GameLiveState& live_state, const ScanResult& last_scan) {
    const Palette& p = Theme();

    // Compact live telemetry & latest scan strip
    if (BeginCard("##tl_live", nullptr, 0.0f, 0.0f, live_state.game_running ? p.emerald : p.border_strong)) {
        ImGui::TextColored(p.text_sec, "%s:", I18n::T("overview.zone"));
        ImGui::SameLine();
        ImGui::TextUnformatted(I18n::T(NetworkZoneKey(live_state.zone)));
        ImGui::SameLine(0.0f, 16.0f);
        ImGui::TextColored(p.text_sec, "%s:", I18n::T("overview.ping"));
        ImGui::SameLine();
        ImGui::Text("%d ms", live_state.ping_ms);
        if (last_scan.valid) {
            ImGui::SameLine(0.0f, 16.0f);
            ImGui::TextColored(p.emerald, "%s: %s", I18n::T("scanner.est_value"),
                               FormatMoney(last_scan.total_estimated_value).c_str());
        }
    }
    EndCard();
    ImGui::Spacing();

    // Quick Presets + Custom Timer Creator
    if (BeginCard("##tl_presets", I18n::T("timers.add_custom"), 0.0f, 0.0f)) {
        if (StudioButton(I18n::T("timers.preset_grow_60"), ImVec2(0, 28))) AddQuickTimer(db, I18n::T("timers.preset_grow_60"), "grow_room", 3600);
        ImGui::SameLine(0.0f, 6.0f);
        if (StudioButton(I18n::T("timers.preset_grow_30"), ImVec2(0, 28))) AddQuickTimer(db, I18n::T("timers.preset_grow_30"), "grow_room", 1800, 3);
        ImGui::SameLine(0.0f, 6.0f);
        if (StudioButton(I18n::T("timers.preset_chem_60"), ImVec2(0, 28))) AddQuickTimer(db, I18n::T("timers.preset_chem_60"), "chem_lab", 3600);
        ImGui::SameLine(0.0f, 6.0f);
        if (StudioButton(I18n::T("timers.preset_cargo"), ImVec2(0, 28)))   AddQuickTimer(db, I18n::T("timers.preset_cargo"), "cargo", 900);
        ImGui::SameLine(0.0f, 6.0f);
        if (StudioButton(I18n::T("timers.preset_prison"), ImVec2(0, 28)))  AddQuickTimer(db, I18n::T("timers.preset_prison"), "prison", 300);

        HairlineSeparator();
        ImGui::SetNextItemWidth(200.0f);
        ImGui::InputTextWithHint("##tm_lbl", I18n::T("timers.label"), custom_timer_label_, sizeof(custom_timer_label_));
        ImGui::SameLine(0.0f, 8.0f);
        ImGui::SetNextItemWidth(90.0f);
        ImGui::InputInt(I18n::T("timers.minutes"), &custom_timer_minutes_);
        custom_timer_minutes_ = ImClamp(custom_timer_minutes_, 1, 240);
        ImGui::SameLine(0.0f, 10.0f);
        std::string add_lbl = std::string(ICON_FA_PLUS) + "  " + I18n::T("timers.add_custom");
        if (StudioButton(add_lbl.c_str(), ImVec2(124.0f, 28.0f), true)) {
            const std::string lbl = custom_timer_label_[0] ? custom_timer_label_ : I18n::T("timers.add_custom");
            AddQuickTimer(db, lbl, "custom", custom_timer_minutes_ * 60, 0, false);
            custom_timer_label_[0] = '\0';
        }
    }
    EndCard();
    ImGui::Spacing();

    int del_idx = -1;
    ImGui::BeginChild("##tm_scroll", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None);
    for (int i = 0; i < static_cast<int>(timers_.size()); ++i) {
        auto& t = timers_[i];
        ImGui::PushID(i);
        const ImVec4 bar = (t.remaining_sec == 0) ? p.emerald : (t.category == "prison" ? p.crimson : (t.active ? p.accent : ImVec4(0, 0, 0, 0)));
        char cid[24];
        std::snprintf(cid, sizeof(cid), "##tm_%d", i);
        if (BeginCard(cid, nullptr, 0.0f, 0.0f, bar)) {
            const float frac = t.duration_sec > 0 ? static_cast<float>(t.remaining_sec) / static_cast<float>(t.duration_sec) : 0.0f;
            StatBar(t.label.c_str(), frac, 1.0f, FormatDuration(t.remaining_sec).c_str(),
                    t.category == "prison" ? p.crimson : p.accent, 180.0f, 8.0f);
            if (StudioButton(t.active ? ICON_FA_PAUSE "##p" : ICON_FA_PLAY "##p", ImVec2(36.0f, 24.0f), !t.active)) {
                t.active = !t.active;
                db.UpsertTimer(t);
            }
            ImGui::SameLine(0.0f, 4.0f);
            if (StudioButton(ICON_FA_ROTATE_LEFT "##r", ImVec2(36.0f, 24.0f))) {
                t.remaining_sec = t.duration_sec;
                db.UpsertTimer(t);
            }
            ImGui::SameLine(0.0f, 4.0f);
            if (StudioButton(t.sound_enabled ? ICON_FA_VOLUME_HIGH "##s" : ICON_FA_VOLUME_XMARK "##s", ImVec2(36.0f, 24.0f))) {
                t.sound_enabled = !t.sound_enabled;
                db.UpsertTimer(t);
            }
            ImGui::SameLine(0.0f, 4.0f);
            if (StudioButton(ICON_FA_TRASH "##d", ImVec2(36.0f, 24.0f))) del_idx = i;
        }
        EndCard();
        ImGui::Dummy(ImVec2(0.0f, 6.0f));
        ImGui::PopID();
    }
    ImGui::EndChild();

    if (del_idx >= 0) {
        db.DeleteTimer(timers_[del_idx].id);
        timers_.erase(timers_.begin() + del_idx);
    }
}

void AppUI::RenderCalculatorsView(Database& db) {
    const Palette& p = Theme();
    const char* ctabs[4] = {
        I18n::T("collections.subtab_grow"), I18n::T("collections.subtab_chem"),
        I18n::T("collections.subtab_jail"), I18n::T("collections.subtab_clan")
    };
    SegmentedTabs("##calc_sub", ctabs, 4, &calc_subtab_);
    ImGui::Spacing();

    const float lw = ImGui::GetContentRegionAvail().x * 0.58f;
    const float rw = ImGui::GetContentRegionAvail().x - lw - Space::Row;

    if (calc_subtab_ == 0) {
        if (BeginCard("##cg_i", I18n::T("calc.grow.title"), lw, 0.0f)) {
            StudioSliderInt(I18n::T("calc.grow.pots"), &grow_in_.pot_count, 1, 36);
            StudioSliderInt(I18n::T("calc.grow.seed_cost"), &grow_in_.seed_cost_each, 0, 10000, "$%.0f");
            StudioSliderInt(I18n::T("calc.grow.yield"), &grow_in_.yield_per_pot, 1, 10);
            StudioSliderInt(I18n::T("calc.grow.sell_price"), &grow_in_.sell_price_per_unit, 100, 25000, "$%.0f");
            StudioSliderInt(I18n::T("calc.grow.base_cycle"), &grow_in_.base_cycle_minutes, 5, 120, "%.0fm");
            StudioSliderInt(I18n::T("calc.grow.speed_lvl"), &grow_in_.speed_upgrade_level, 0, 5);
        }
        EndCard();
        ImGui::SameLine(0.0f, Space::Row);
        const auto res = rr::calc::CalculateGrowRoom(grow_in_);
        if (BeginCard("##cg_o", I18n::T("collections.subtab_grow"), rw, 0.0f, p.emerald)) {
            KpiMetric(I18n::T("calc.grow.net_hour"), FormatMoney(static_cast<int>(std::lround(res.net_profit_per_hour))).c_str(), nullptr, p.emerald);
            HairlineSeparator();
            char cyc[32]; std::snprintf(cyc, sizeof(cyc), "%.1f min", res.effective_cycle_minutes);
            KpiMetric(I18n::T("calc.grow.effective_cycle"), cyc);
            ImGui::Spacing();
            KpiMetric(I18n::T("calc.grow.net_cycle"), FormatMoney(static_cast<int>(std::lround(res.net_profit_per_cycle))).c_str(), nullptr, p.accent);
            ImGui::Spacing();
            std::string tb = std::string(ICON_FA_STOPWATCH) + " " + I18n::T("timers.start");
            if (StudioButton(tb.c_str(), ImVec2(-1.0f, 30.0f), true)) {
                AddQuickTimer(db, I18n::T("collections.subtab_grow"), "grow_room",
                              static_cast<int>(std::lround(res.effective_cycle_minutes * 60.0)), grow_in_.speed_upgrade_level);
                tools_subtab_ = 0;
            }
        }
        EndCard();
    } else if (calc_subtab_ == 1) {
        if (BeginCard("##cc_i", I18n::T("calc.chem.title"), lw, 0.0f)) {
            StudioSliderInt(I18n::T("calc.chem.batches"), &chem_in_.batch_count, 1, 12);
            StudioSliderInt(I18n::T("calc.chem.input_cost"), &chem_in_.input_material_cost, 0, 50000, "$%.0f");
            StudioSliderInt(I18n::T("calc.chem.output_units"), &chem_in_.output_units_per_batch, 1, 20);
            StudioSliderInt(I18n::T("calc.chem.output_price"), &chem_in_.output_sell_price, 100, 50000, "$%.0f");
            StudioSliderInt(I18n::T("calc.chem.brew_min"), &chem_in_.base_brew_minutes, 5, 120, "%.0fm");
            StudioSliderInt(I18n::T("calc.chem.upgrade_lvl"), &chem_in_.lab_upgrade_level, 0, 5);
        }
        EndCard();
        ImGui::SameLine(0.0f, Space::Row);
        const auto res = rr::calc::CalculateChemLab(chem_in_);
        if (BeginCard("##cc_o", I18n::T("collections.subtab_chem"), rw, 0.0f, p.slate_blue)) {
            KpiMetric(I18n::T("calc.chem.net_hour"), FormatMoney(static_cast<int>(std::lround(res.net_profit_per_hour))).c_str(), nullptr, p.emerald);
            HairlineSeparator();
            char cyc[32]; std::snprintf(cyc, sizeof(cyc), "%.1f min", res.effective_brew_minutes);
            KpiMetric(I18n::T("calc.chem.effective_brew"), cyc);
            ImGui::Spacing();
            KpiMetric(I18n::T("calc.chem.net_batch"), FormatMoney(static_cast<int>(std::lround(res.net_profit_per_batch))).c_str(), nullptr, p.accent);
            ImGui::Spacing();
            std::string tb = std::string(ICON_FA_FLASK) + " " + I18n::T("timers.start");
            if (StudioButton(tb.c_str(), ImVec2(-1.0f, 30.0f), true)) {
                AddQuickTimer(db, I18n::T("collections.subtab_chem"), "chem_lab",
                              static_cast<int>(std::lround(res.effective_brew_minutes * 60.0)), chem_in_.lab_upgrade_level);
                tools_subtab_ = 0;
            }
        }
        EndCard();
    } else if (calc_subtab_ == 2) {
        if (BeginCard("##cj_i", I18n::T("calc.jail.title"), lw, 0.0f)) {
            StudioSliderInt(I18n::T("calc.jail.stars"), &jail_in_.wanted_stars, 1, 5);
            StudioSliderInt(I18n::T("calc.jail.base_sec"), &jail_in_.base_sentence_sec, 60, 900, "%.0fs");
            StudioSliderInt(I18n::T("calc.jail.extra_sec"), &jail_in_.extra_sec_per_star, 0, 300, "%.0fs");
            StudioSliderInt(I18n::T("calc.jail.bail_rate"), &jail_in_.bail_per_minute, 0, 10000, "$%.0f");
            StudioSliderInt(I18n::T("calc.jail.lawyer_lvl"), &jail_in_.lawyer_upgrade_level, 0, 5);
            StudioSliderInt(I18n::T("calc.jail.tasks"), &jail_in_.tasks_completed, 0, 20);
        }
        EndCard();
        ImGui::SameLine(0.0f, Space::Row);
        const auto res = rr::calc::CalculateJailTime(jail_in_);
        if (BeginCard("##cj_o", I18n::T("collections.subtab_jail"), rw, 0.0f, p.crimson)) {
            KpiMetric(I18n::T("calc.jail.effective_time"), FormatDuration(res.effective_sentence_sec).c_str(), nullptr, p.crimson);
            HairlineSeparator();
            KpiMetric(I18n::T("calc.jail.estimated_bail"), FormatMoney(res.estimated_bail_cost).c_str(), nullptr, p.accent);
            ImGui::Spacing();
            std::string tb = std::string(ICON_FA_HANDCUFFS) + " " + I18n::T("timers.start");
            if (StudioButton(tb.c_str(), ImVec2(-1.0f, 30.0f), true)) {
                AddQuickTimer(db, I18n::T("collections.subtab_jail"), "prison", res.effective_sentence_sec);
                tools_subtab_ = 0;
            }
        }
        EndCard();
    } else {
        if (BeginCard("##cl_i", I18n::T("calc.clan.title"), lw, 0.0f)) {
            StudioSliderInt(I18n::T("calc.clan.level"), &clan_in_.business_level, 1, 10);
            StudioSliderInt(I18n::T("calc.clan.members"), &clan_in_.member_count, 1, 30);
            StudioSliderInt(I18n::T("calc.clan.base_income"), &clan_in_.base_hourly_income, 1000, 200000, "$%.0f");
            StudioSliderInt(I18n::T("calc.clan.upkeep"), &clan_in_.upkeep_per_hour, 0, 50000, "$%.0f");
            float tax = static_cast<float>(clan_in_.clan_tax_percent);
            if (StudioSlider(I18n::T("calc.clan.tax"), &tax, 0.0f, 50.0f, "%.0f%%")) clan_in_.clan_tax_percent = tax;
            StudioSliderInt(I18n::T("calc.clan.hours"), &clan_in_.hours_active, 1, 24, "%.0fh");
        }
        EndCard();
        ImGui::SameLine(0.0f, Space::Row);
        const auto res = rr::calc::CalculateClanBusiness(clan_in_);
        if (BeginCard("##cl_o", I18n::T("collections.subtab_clan"), rw, 0.0f, p.accent)) {
            KpiMetric(I18n::T("calc.clan.member_hour"), FormatMoney(static_cast<int>(std::lround(res.per_member_hourly))).c_str(), nullptr, p.emerald);
            HairlineSeparator();
            KpiMetric(I18n::T("calc.clan.net_hour"), FormatMoney(static_cast<int>(std::lround(res.net_hourly))).c_str());
            ImGui::Spacing();
            KpiMetric(I18n::T("calc.clan.total_period"), FormatMoney(static_cast<int>(std::lround(res.total_net_for_period))).c_str(), nullptr, p.accent);
        }
        EndCard();
    }
}

void AppUI::RenderRunHistoryView(const AppSettings& /*settings*/) {
    const Palette& p = Theme();

    int total = static_cast<int>(runs_.size()), ext = 0, ping_sum = 0, ping_cnt = 0;
    long long tot_sec = 0, tot_loot = 0;
    for (const auto& r : runs_) {
        if (r.outcome == "Extracted") ++ext;
        tot_sec += r.duration_sec;
        tot_loot += r.estimated_loot_value;
        if (r.avg_ping > 0) { ping_sum += r.avg_ping; ++ping_cnt; }
    }
    const double surv = total > 0 ? (100.0 * ext / total) : 0.0;
    const int avg_p = ping_cnt > 0 ? (ping_sum / ping_cnt) : 0;

    if (BeginCard("##rh_kpi", nullptr, 0.0f, 0.0f)) {
        if (ImGui::BeginTable("##rh_kt", 4, ImGuiTableFlags_SizingStretchSame)) {
            ImGui::TableNextRow();
            char b[32];
            ImGui::TableSetColumnIndex(0);
            std::snprintf(b, sizeof(b), "%d", total);
            KpiMetric(I18n::T("runs.total_runs"), b, FormatDuration(static_cast<int>(tot_sec)).c_str());

            ImGui::TableSetColumnIndex(1);
            std::snprintf(b, sizeof(b), "%.0f%%", surv);
            KpiMetric(I18n::T("runs.survival_rate"), b, nullptr, surv >= 50.0 ? p.emerald : p.amber);

            ImGui::TableSetColumnIndex(2);
            std::snprintf(b, sizeof(b), "%dms", avg_p);
            KpiMetric(I18n::T("runs.avg_ping"), avg_p > 0 ? b : "--");

            ImGui::TableSetColumnIndex(3);
            KpiMetric(I18n::T("runs.total_loot"), FormatMoney(static_cast<int>(tot_loot)).c_str(), nullptr, p.emerald);
            ImGui::EndTable();
        }
    }
    EndCard();
    ImGui::Spacing();

    // Mini matte earnings sparkline + table
    const float rem_h = ImMax(160.0f, ImGui::GetContentRegionAvail().y);
    if (BeginCard("##rh_tbl_c", nullptr, 0.0f, rem_h)) {
        if (runs_.empty()) {
            ImGui::TextColored(p.text_sec, "%s", I18n::T("runs.no_runs"));
        } else {
            // Compact 64px profit sparkline bar chart
            const ImVec2 cp0 = ImGui::GetCursorScreenPos();
            const float cw = ImGui::GetContentRegionAvail().x;
            const float ch = 58.0f;
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const int n = std::min(20, static_cast<int>(runs_.size()));
            int mv = 1000;
            for (int i = 0; i < n; ++i) mv = std::max(mv, runs_[i].estimated_loot_value);
            const float sx = cw / static_cast<float>(std::max(1, n));
            const float bw = ImClamp(sx * 0.55f, 5.0f, 22.0f);
            dl->AddLine(ImVec2(cp0.x, cp0.y + ch), ImVec2(cp0.x + cw, cp0.y + ch), ColU32(p.border), 1.0f);
            for (int i = 0; i < n; ++i) {
                const auto& r = runs_[n - 1 - i];
                const float bh = ImMax(3.0f, (ch - 6.0f) * static_cast<float>(r.estimated_loot_value) / static_cast<float>(mv));
                const float x0 = cp0.x + i * sx + (sx - bw) * 0.5f;
                dl->AddRectFilled(ImVec2(x0, cp0.y + ch - bh), ImVec2(x0 + bw, cp0.y + ch),
                                  ColU32(r.outcome == "Extracted" ? p.accent : p.crimson, 0.80f), 2.0f, ImDrawFlags_RoundCornersTop);
            }
            ImGui::Dummy(ImVec2(cw, ch + 8.0f));

            const ImGuiTableFlags tf = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp;
            if (ImGui::BeginTable("##rh_tbl", 6, tf, ImGui::GetContentRegionAvail())) {
                ImGui::TableSetupScrollFreeze(0, 1);
                ImGui::TableSetupColumn(I18n::T("runs.col_date"),     ImGuiTableColumnFlags_WidthStretch, 1.3f);
                ImGui::TableSetupColumn(I18n::T("runs.col_outcome"),  ImGuiTableColumnFlags_WidthFixed,   98.0f);
                ImGui::TableSetupColumn(I18n::T("runs.col_duration"), ImGuiTableColumnFlags_WidthFixed,   72.0f);
                ImGui::TableSetupColumn(I18n::T("runs.col_ping"),     ImGuiTableColumnFlags_WidthFixed,   90.0f);
                ImGui::TableSetupColumn(I18n::T("runs.col_loot"),     ImGuiTableColumnFlags_WidthFixed,   86.0f);
                ImGui::TableSetupColumn(I18n::T("runs.col_clip"),     ImGuiTableColumnFlags_WidthFixed,   84.0f);
                ImGui::TableHeadersRow();
                for (size_t i = 0; i < runs_.size(); ++i) {
                    const auto& r = runs_[i];
                    ImGui::TableNextRow();
                    ImGui::PushID(static_cast<int>(i));
                    ImGui::TableSetColumnIndex(0); ImGui::TextUnformatted(r.started_at.c_str());
                    ImGui::TableSetColumnIndex(1); StatusBadge(TranslateOutcome(r.outcome), OutcomeColor(r.outcome));
                    ImGui::TableSetColumnIndex(2); ImGui::TextUnformatted(FormatDuration(r.duration_sec).c_str());
                    ImGui::TableSetColumnIndex(3); ImGui::TextColored(p.text_sec, "%s %dms", r.server_region.c_str(), r.avg_ping);
                    ImGui::TableSetColumnIndex(4); ImGui::TextColored(p.emerald, "%s", FormatMoney(r.estimated_loot_value).c_str());
                    ImGui::TableSetColumnIndex(5);
                    if (!r.clip_path.empty()) {
                        if (ImGui::SmallButton(ICON_FA_FILM)) OpenLocalFile(r.clip_path);
                    } else {
                        ImGui::TextColored(p.text_dim, "-");
                    }
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
        }
    }
    EndCard();
}

// ============================================================================
// TAB 5: SETTINGS (Ultra-Clean Compact 2-Column)
// ============================================================================
void AppUI::RenderSettingsTab(Database& db,
                              AppSettings& settings,
                              ApiSync* api_sync,
                              const AppCallbacks& callbacks) {
    const Palette& p = Theme();

    bool dirty = false;
    const float avail_w = ImGui::GetContentRegionAvail().x;
    const float lw = avail_w * 0.52f - Space::Row * 0.5f;
    const float rw = avail_w - lw - Space::Row;

    ImGui::BeginGroup();
    if (BeginCard("##s_gen", I18n::T("settings.general"), lw, 0.0f)) {
        ImGui::TextColored(p.text_sec, "%s", I18n::T("settings.language"));
        ImGui::SameLine(ImGui::GetContentRegionMax().x - 160.0f);
        int lang_idx = (settings.language == "tr") ? 1 : 0;
        const char* langs[2] = { I18n::T("settings.language_en"), I18n::T("settings.language_tr") };
        if (SegmentedTabs("##s_lang", langs, 2, &lang_idx)) {
            settings.language = (lang_idx == 1) ? "tr" : "en";
            I18n::Instance().SetLanguage(settings.language);
            dirty = true;
        }
        if (PillToggle(I18n::T("settings.reduce_motion"), &settings.reduce_motion)) {
            ReduceMotion() = settings.reduce_motion;
            dirty = true;
        }
    }
    EndCard();
    ImGui::Spacing();

    if (BeginCard("##s_hud", I18n::T("settings.overlay"), lw, 0.0f)) {
        if (PillToggle(I18n::T("settings.overlay_visible"), &settings.overlay_visible)) dirty = true;
        if (PillToggle(I18n::T("settings.show_status_pill"), &settings.show_status_pill)) dirty = true;
        if (PillToggle(I18n::T("settings.show_pinned_heist_hud"), &settings.show_pinned_heist_hud)) dirty = true;
        if (PillToggle(I18n::T("settings.show_minimap"), &settings.show_minimap)) dirty = true;
        float op = settings.overlay_opacity * 100.0f;
        if (StudioSlider(I18n::T("settings.overlay_opacity"), &op, 30.0f, 100.0f, "%.0f%%", 120.0f)) {
            settings.overlay_opacity = op / 100.0f;
            dirty = true;
        }
        if (StudioSlider(I18n::T("settings.minimap_size"), &settings.minimap_size, 140.0f, 320.0f, "%.0fpx", 120.0f)) dirty = true;
        if (PillToggle(I18n::T("settings.popout_map"), &settings.popout_map_window)) dirty = true;
    }
    EndCard();
    ImGui::Spacing();

    if (BeginCard("##s_scan", I18n::T("settings.scanner"), lw, 0.0f)) {
        if (PillToggle(I18n::T("settings.scan_auto"), &settings.scan_mode_auto)) dirty = true;
        if (StudioSliderInt(I18n::T("settings.scan_interval"), &settings.scan_interval_ms, 500, 3000, "%.0fms", 120.0f)) dirty = true;
    }
    EndCard();
    ImGui::EndGroup();

    ImGui::SameLine(0.0f, Space::Row);
    ImGui::BeginGroup();

    if (BeginCard("##s_keys", I18n::T("settings.hotkeys"), rw, 0.0f)) {
        auto krow = [&](const char* key_i18n, const std::string& bind) {
            ImGui::TextColored(p.text_sec, "%s", I18n::T(key_i18n));
            ImGui::SameLine(ImGui::GetContentRegionMax().x - 68.0f);
            HotkeyBadge(bind.c_str());
        };
        krow("settings.hotkey_menu",    settings.hotkey_menu);
        krow("settings.hotkey_scan",    settings.hotkey_scan);
        krow("settings.hotkey_map",     settings.hotkey_map);
        krow("settings.hotkey_overlay", settings.hotkey_overlay);
        krow("settings.hotkey_clip",    settings.hotkey_clip);
    }
    EndCard();
    ImGui::Spacing();

    if (BeginCard("##s_aud_ff", I18n::T("settings.recorder"), rw, 0.0f, settings.ffmpeg_enabled ? p.amber : ImVec4(0, 0, 0, 0))) {
        if (PillToggle(I18n::T("settings.sound_enabled"), &settings.sound_alerts_enabled)) dirty = true;
        float vol = settings.sound_volume * 100.0f;
        if (StudioSlider(I18n::T("settings.sound_volume"), &vol, 0.0f, 100.0f, "%.0f%%", 110.0f)) {
            settings.sound_volume = vol / 100.0f;
            dirty = true;
        }
        HairlineSeparator();
        if (PillToggle(I18n::T("settings.ffmpeg_enabled"), &settings.ffmpeg_enabled)) dirty = true;
        ImGui::TextColored(p.text_dim, "%s", I18n::T("settings.ffmpeg_warning"));
        if (StudioSliderInt(I18n::T("settings.ffmpeg_buffer"), &settings.ffmpeg_buffer_sec, 15, 120, "%.0fs", 110.0f)) dirty = true;
    }
    EndCard();
    ImGui::Spacing();

    if (BeginCard("##s_data", I18n::T("settings.data"), rw, 0.0f)) {
        const bool syncing = api_sync && api_sync->IsSyncing();
        std::string slbl = std::string(ICON_FA_ARROWS_ROTATE) + "  " +
                           (syncing ? I18n::T("app.status.syncing") : I18n::T("settings.sync_now"));
        if (StudioButton(slbl.c_str(), ImVec2(-1.0f, 30.0f), true, syncing)) {
            if (callbacks.on_sync_data) callbacks.on_sync_data();
            else if (api_sync) {
                api_sync->StartSyncAsync(db, [this, &db](const SyncResult& res) {
                    last_sync_status_ = res.status_message;
                    if (res.ok) ReloadData(db);
                });
            }
        }
        if (callbacks.on_quit) {
            ImGui::Spacing();
            std::string qlbl = std::string(ICON_FA_XMARK) + "  " + I18n::T("hud.quit");
            if (StudioButton(qlbl.c_str(), ImVec2(-1.0f, 28.0f), false)) {
                callbacks.on_quit();
            }
        }
        HairlineSeparator();
        ImGui::TextColored(p.text_dim, "%s", I18n::T("settings.anticheat_note"));
    }
    EndCard();
    ImGui::EndGroup();

    if (dirty) {
        db.SaveSettings(settings);
        if (callbacks.on_settings_changed) callbacks.on_settings_changed(settings);
    }
}

} // namespace rr::ui
