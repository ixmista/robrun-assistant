#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace rr {

struct Item {
    std::string slug;
    std::string name_en;
    std::string name_tr;
    std::string category;
    std::string item_type;
    std::string tier;
    std::string rarity;
    int width = 1;
    int height = 1;
    int stack_size = 1;
    int sell_price = 0;
    int buy_price = 0;
    double value_per_slot = 0.0;
    std::string icon_slug;
    std::string note_text;
    std::string description_text;
    std::string stats_json;
    std::string shipment_tier;
    int shipment_price = 0;

    int Slots() const {
        return std::max(1, width * height);
    }

    const std::string& DisplayName(const std::string& lang) const {
        if (lang == "tr" && !name_tr.empty()) {
            return name_tr;
        }
        return name_en;
    }
};

struct WeaponStats {
    std::string slug;
    std::string name;
    double damage = 0.0;
    double headshot_mult = 1.0;
    double rpm = 0.0;
    int mag_size = 0;
    double range_m = 0.0;
    double reload_s = 0.0;
    double aim_s = 0.0;
    double draw_s = 0.0;
    double dps_body = 0.0;
    double dps_head = 0.0;
    double ttk_100_body = 0.0;
    double ttk_100_head = 0.0;

    // Optional metadata populated from MetaForge weapons/items
    std::string weapon_class;
    std::string rarity;
    int width = 1;
    int height = 1;
    int sell_price = 0;
    int buy_price = 0;
    std::string icon_slug;
};

struct CollectionItemReq {
    std::string item_slug;
    std::string item_name;
    int required_qty = 1;
    int owned_qty = 0;
    std::string icon_slug;

    int RemainingQty() const {
        return std::max(0, required_qty - owned_qty);
    }

    bool IsSatisfied() const {
        return owned_qty >= required_qty;
    }
};

struct CollectionSet {
    int id = 0;
    std::string name_en;
    std::string name_tr;
    std::string crate_tier; // e.g., "Basic", "Rare", "Unique"
    int payout_value = 0;
    std::vector<CollectionItemReq> items;
    std::string source_note;

    const std::string& DisplayName(const std::string& lang) const {
        if (lang == "tr" && !name_tr.empty()) {
            return name_tr;
        }
        return name_en;
    }

    int TotalRequired() const {
        int total = 0;
        for (const auto& item : items) {
            total += std::max(0, item.required_qty);
        }
        return total;
    }

    int TotalOwned() const {
        int total = 0;
        for (const auto& item : items) {
            total += std::min(std::max(0, item.owned_qty), std::max(0, item.required_qty));
        }
        return total;
    }

    bool IsComplete() const {
        return !items.empty() && TotalOwned() >= TotalRequired();
    }

    float CompletionRatio() const {
        const int req = TotalRequired();
        if (req <= 0) return 0.0f;
        return static_cast<float>(TotalOwned()) / static_cast<float>(req);
    }
};

struct HeistRequirement {
    std::string item_slug;
    std::string name;
    std::string role;
    std::string why_text;
    int sell_price = 0;
    std::string barter_summary;

    // v2.0.0 enriched gear details
    std::string icon_slug;
    int qty = 1;
    int buy_price = 0;
    std::string rarity;
    std::string purchase_source;
    std::string barter_json;
    std::string opens_summary;
};

struct HeistLootItem {
    std::string item_slug;
    std::string name;
    std::string icon_slug;
    std::string rarity;
    int min_qty = 1;
    int max_qty = 1;
    int sell_price = 0;
};

struct HeistSpot {
    std::string spot_type;
    int count = 0;
    int random_count = 0;
    double unlock_sec = 0.0;
    int drill_sec = 0;
    std::string drill_item_slug;
    std::string drill_item_name;
    std::string drill_icon_slug;
};

struct Heist {
    int id = 0;
    std::string slug;
    std::string name;
    std::string heist_type;
    std::string description;
    double map_lat = 0.0;
    double map_lng = 0.0;
    int open_seconds = 0;
    std::string best_find;
    int potential_value = 0;
    std::vector<HeistRequirement> requirements;
    bool pinned = false;

    // v2.0.0 complete MetaForge heist breakdown (drills, USBs, security, spots, loot)
    int drill_count = 0;
    int mini_drill_count = 0;
    std::string drill_info;
    int usb_count = 0;
    std::string usb_info;
    int camera_count = 0;
    int alarm_count = 0;
    std::string security_level;
    std::string security_summary;
    int spots_count = 0;
    int random_spots_count = 0;
    int guaranteed_cash_min = 0;
    int guaranteed_cash_max = 0;
    std::string best_find_slug;
    std::string best_find_icon;
    int best_find_sell = 0;
    std::vector<HeistSpot> spots;
    std::vector<HeistLootItem> guaranteed_loot;
    std::vector<HeistLootItem> possible_loot;
    std::string spots_json;
    std::string guaranteed_loot_json;
    std::string possible_loot_json;
};

struct MapMarker {
    int id = 0;
    std::string map_id; // e.g. "looty_bay", "sales_center", "lennys_motel", "prison"
    std::string category; // e.g. "heist", "key_door", "safe", "atm", "buyer", "cargo", "custom"
    std::string label_en;
    std::string label_tr;
    double x_norm = 0.5;
    double y_norm = 0.5;
    std::string linked_slug;
    std::string notes;
    bool user_created = false;

    const std::string& DisplayLabel(const std::string& lang) const {
        if (lang == "tr" && !label_tr.empty()) {
            return label_tr;
        }
        return label_en;
    }
};

struct TimerEntry {
    int id = 0;
    std::string label;
    std::string category; // e.g. "prison", "grow_room", "chem_lab", "cargo", "raid", "custom"
    int duration_sec = 0;
    int remaining_sec = 0;
    int upgrade_level = 0;
    bool active = false;
    bool auto_triggered = false;
    bool sound_enabled = true;
};

struct RunRecord {
    int id = 0;
    std::string started_at;
    std::string ended_at;
    int duration_sec = 0;
    std::string outcome; // e.g. "Extracted", "Dead", "Arrested", "Disconnected", "InProgress"
    int ko_count = 0;
    int death_count = 0;
    int jail_sec = 0;
    int avg_ping = 0;
    std::string server_region;
    int estimated_loot_value = 0;
    std::string clip_path;
    std::string notes;
};

struct ClipRecord {
    int id = 0;
    int run_id = 0;
    std::string created_at;
    std::string file_path;
    int duration_sec = 0;
    std::string trigger_reason;
    std::string notes;
};

enum class NetworkZone {
    Unknown,
    MainMenu,
    Realm,
    Settlement,
    InBattle,
    Hub,
    Prison
};

enum class PlayerLifeState {
    Idle,
    InVehicle,
    Swimming,
    KnockedOut,
    Dead
};

struct GameLiveState {
    bool game_running = false;
    NetworkZone zone = NetworkZone::Unknown;
    PlayerLifeState life_state = PlayerLifeState::Idle;
    int ping_ms = 0;
    std::string region;
    bool has_party = false;
    int active_run_sec = 0;
    int active_jail_sec = 0;
    int run_ko_count = 0;
    int run_death_count = 0;
    std::string last_event_text;
};

enum class LootPriority {
    CollectionNeeded,
    HighValueSlot,
    HeistBarter,
    Neutral,
    LowValueDrop
};

struct ScanBox {
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
    std::string item_slug;
    std::string display_name;
    LootPriority priority = LootPriority::Neutral;
    double value_per_slot = 0.0;
    int sell_price = 0;
    std::string tag;
    std::string advice;
    float confidence = 0.0f;
};

struct ScanResult {
    bool valid = false;
    double elapsed_ms = 0.0;
    int total_estimated_value = 0;
    std::string drop_keep_summary;
    std::vector<ScanBox> boxes;
};

struct AppSettings {
    std::string language = "en";
    bool overlay_visible = true;
    float overlay_opacity = 0.90f;
    bool reduce_motion = false;
    bool scan_mode_auto = false;
    int scan_interval_ms = 850;
    bool show_minimap = true;
    float minimap_size = 200.0f;
    bool popout_map_window = false;
    bool ffmpeg_enabled = false;
    int ffmpeg_buffer_sec = 30;
    bool sound_alerts_enabled = true;
    float sound_volume = 0.6f;
    std::string hotkey_scan = "Alt+F";
    std::string hotkey_overlay = "Alt+G";
    std::string hotkey_map = "Alt+M";
    std::string hotkey_clip = "F9";
    std::string custom_log_path;

    // v2.0.0 in-game overlay & HUD preferences
    std::string hotkey_menu = "Insert";
    bool show_pinned_heist_hud = true;
    bool show_status_pill = true;
};

inline const char* NetworkZoneKey(NetworkZone zone) {
    switch (zone) {
        case NetworkZone::MainMenu:   return "zone.main_menu";
        case NetworkZone::Realm:      return "zone.realm";
        case NetworkZone::Settlement: return "zone.settlement";
        case NetworkZone::InBattle:   return "zone.in_battle";
        case NetworkZone::Hub:        return "zone.hub";
        case NetworkZone::Prison:     return "zone.prison";
        case NetworkZone::Unknown:
        default:                      return "zone.unknown";
    }
}

inline const char* PlayerLifeStateKey(PlayerLifeState state) {
    switch (state) {
        case PlayerLifeState::InVehicle:  return "life.in_vehicle";
        case PlayerLifeState::Swimming:   return "life.swimming";
        case PlayerLifeState::KnockedOut: return "life.knocked_out";
        case PlayerLifeState::Dead:       return "life.dead";
        case PlayerLifeState::Idle:
        default:                          return "life.idle";
    }
}

} // namespace rr
