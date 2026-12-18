#pragma once

#include "data/api_sync.h"
#include "data/calculators.h"
#include "data/database.h"
#include "data/i18n.h"
#include "data/models.h"
#include "ui/tactical_map.h"
#include "ui/texture_cache.h"
#include "ui/theme.h"

#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

struct ID3D11Device;

namespace rr::ui {

enum class NavTab {
    Heists = 0,     // Hero tab: visual drill/USB/key/security heist loadout & blueprint
    ItemsGear,      // Sub-pills: Items (482) | Weapons (46) | Collections (34)
    TacticalMap,    // Interactive real-texture map w/ heist requirement tooltips
    Tools,          // Sub-pills: Timers | Calculators | Run History
    Settings        // Compact 2-column settings, EN/TR, hotkeys, FFmpeg, sync
};

struct AppCallbacks {
    std::function<void()> on_trigger_scan;
    std::function<void()> on_toggle_map_overlay;
    std::function<void()> on_save_clip;
    std::function<void()> on_test_chime;
    std::function<void(const TimerEntry&)> on_timer_finished;
    std::function<void(const AppSettings&)> on_settings_changed;
    std::function<void()> on_sync_data;
    std::function<void()> on_quit;
};

class AppUI {
public:
    AppUI() = default;

    // Call once after ImGui + D3D11 init and Database::Open
    void Initialize(Database& db,
                    AppSettings& settings,
                    ID3D11Device* d3d_device = nullptr,
                    const std::string& assets_root = "assets");

    void Shutdown();

    // Reload cached items/weapons/heists/collections/timers/runs from SQLite
    void ReloadData(Database& db);

    // Advances active timers & resets per-frame texture decode budget
    void Tick(float dt_sec, Database& db, const GameLiveState& live_state, const AppCallbacks& callbacks);

    // Renders the centered compact floating in-game studio menu (~920x580) over a subtle dark scrim.
    // Clicking the INS/Close button sets `*menu_open = false` cleanly.
    void Render(Database& db,
                AppSettings& settings,
                const GameLiveState& live_state,
                const ScanResult& last_scan,
                ApiSync* api_sync,
                const AppCallbacks& callbacks,
                bool* menu_open = nullptr);

    // Shared state accessors for HudOverlay & main.cpp
    TacticalMap& GetTacticalMap() { return tactical_map_; }
    TextureCache& GetTextureCache() { return textures_; }
    const std::vector<TimerEntry>& GetTimers() const { return timers_; }
    const std::vector<Heist>& GetHeists() const { return heists_; }
    std::vector<Heist>& GetHeistsMutable() { return heists_; }
    const std::vector<MapMarker>& GetMarkers() const { return markers_; }

    void SetActiveTab(NavTab tab) { active_tab_ = tab; }

private:
    void RenderTopBar(const GameLiveState& live_state, const AppCallbacks& callbacks, bool* menu_open);
    void RenderHeistsTab(Database& db, const AppSettings& settings);
    void RenderItemsGearTab(Database& db, const AppSettings& settings);
    void RenderTacticalMapTab(Database& db, AppSettings& settings, const AppCallbacks& callbacks);
    void RenderToolsTab(Database& db, const AppSettings& settings, const GameLiveState& live_state, const ScanResult& last_scan);
    void RenderSettingsTab(Database& db, AppSettings& settings, ApiSync* api_sync, const AppCallbacks& callbacks);

    // Items & Gear sub-views
    void RenderItemsGridView(Database& db, const AppSettings& settings);
    void RenderWeaponsCompareView(const AppSettings& settings);
    void RenderCollectionsVisualView(Database& db, const AppSettings& settings);

    // Tools sub-views
    void RenderTimersView(Database& db, const GameLiveState& live_state, const ScanResult& last_scan);
    void RenderCalculatorsView(Database& db);
    void RenderRunHistoryView(const AppSettings& settings);

    // Helpers
    const Item* FindItemBySlug(const std::string& slug) const;
    void AddQuickTimer(Database& db, const std::string& label, const std::string& category,
                       int duration_sec, int upgrade_level = 0, bool auto_triggered = false);
    void JumpToMapForKey(const std::string& item_slug, Database& db);
    void JumpToMapForHeist(const std::string& heist_slug, Database& db);

    NavTab active_tab_ = NavTab::Heists;
    TextureCache textures_;
    TacticalMap tactical_map_;

    // Cached SQLite data
    std::vector<Item> items_;
    std::unordered_map<std::string, size_t> item_index_by_slug_;
    std::vector<std::string> item_categories_;
    std::vector<std::string> item_rarities_;
    std::vector<WeaponStats> weapons_;
    std::vector<Heist> heists_;
    std::vector<CollectionSet> collections_;
    std::vector<TimerEntry> timers_;
    std::vector<RunRecord> runs_;
    std::vector<MapMarker> markers_;
    bool data_loaded_ = false;

    // Heists tab state
    char heist_search_[96] = "";
    int heist_tier_filter_ = 0; // 0: All, 1: Major, 2: Stores, 3: Mansions, 4: Pinned
    std::string selected_heist_slug_;

    // Items & Gear tab state
    int gear_subtab_ = 0; // 0: Items, 1: Weapons, 2: Collections
    char item_search_[128] = "";
    int item_category_idx_ = 0;
    int item_sort_idx_ = 0; // 0: $/slot, 1: Sell, 2: Buy, 3: Size
    std::string selected_item_slug_;

    int weapon_slot_idx_[2] = { 0, 1 };
    float weapon_target_hp_ = 100.0f;
    char weapon_search_[96] = "";

    int collection_tier_filter_ = 0; // 0: All, 1: Basic, 2: Rare, 3: Unique
    char collection_search_[96] = "";

    // Tools tab state
    int tools_subtab_ = 0; // 0: Timers, 1: Calculators, 2: Runs
    int calc_subtab_ = 0;  // 0: Grow, 1: Chem, 2: Jail, 3: Clan
    char custom_timer_label_[96] = "";
    int custom_timer_minutes_ = 15;
    bool custom_timer_sound_ = true;
    float timer_accum_sec_ = 0.0f;
    bool prev_in_prison_ = false;

    rr::calc::GrowRoomInput grow_in_{};
    rr::calc::ChemLabInput chem_in_{};
    rr::calc::JailInput jail_in_{};
    rr::calc::ClanBusinessInput clan_in_{};

    // Settings tab state
    char custom_log_path_buf_[260] = "";
    bool log_path_initialized_ = false;
    std::string last_sync_status_;
};

} // namespace rr::ui
