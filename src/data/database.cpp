#include "data/database.h"

#include "data/calculators.h"

#include <algorithm>
#include <cctype>
#include <sstream>

#if __has_include(<sqlite3.h>)
#include <sqlite3.h>
#elif __has_include("sqlite/sqlite3.h")
#include "sqlite/sqlite3.h"
#else
#include "sqlite3.h"
#endif

#if __has_include(<nlohmann/json.hpp>)
#include <nlohmann/json.hpp>
#else
#include "nlohmann/json.hpp"
#endif

namespace rr {

namespace {

std::string PathToUtf8(const std::filesystem::path& p) {
    const auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

std::string ColText(sqlite3_stmt* stmt, int col) {
    const unsigned char* txt = sqlite3_column_text(stmt, col);
    return txt ? reinterpret_cast<const char*>(txt) : std::string{};
}

std::string ToLowerAscii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

class ScopedStmt {
public:
    ScopedStmt(sqlite3* db, const char* sql) {
        if (db && sqlite3_prepare_v2(db, sql, -1, &stmt_, nullptr) != SQLITE_OK) {
            stmt_ = nullptr;
        }
    }
    ~ScopedStmt() {
        if (stmt_) {
            sqlite3_finalize(stmt_);
        }
    }
    ScopedStmt(const ScopedStmt&) = delete;
    ScopedStmt& operator=(const ScopedStmt&) = delete;

    sqlite3_stmt* get() const { return stmt_; }
    explicit operator bool() const { return stmt_ != nullptr; }

private:
    sqlite3_stmt* stmt_ = nullptr;
};

int ParseIntOr(const std::string& s, int fallback) {
    if (s.empty()) return fallback;
    try {
        return std::stoi(s);
    } catch (...) {
        return fallback;
    }
}

float ParseFloatOr(const std::string& s, float fallback) {
    if (s.empty()) return fallback;
    try {
        return std::stof(s);
    } catch (...) {
        return fallback;
    }
}

bool ParseBoolOr(const std::string& s, bool fallback) {
    if (s.empty()) return fallback;
    const auto low = ToLowerAscii(s);
    if (low == "1" || low == "true" || low == "yes") return true;
    if (low == "0" || low == "false" || low == "no") return false;
    return fallback;
}

std::vector<HeistSpot> ParseSpotsJson(const std::string& raw) {
    std::vector<HeistSpot> out;
    if (raw.empty() || raw == "[]") return out;
    try {
        const auto arr = nlohmann::json::parse(raw);
        if (!arr.is_array()) return out;
        out.reserve(arr.size());
        for (const auto& j : arr) {
            HeistSpot sp;
            sp.spot_type = j.value("spot_type", std::string{});
            sp.count = j.value("count", 0);
            sp.random_count = j.value("random_count", 0);
            sp.unlock_sec = j.value("unlock_sec", 0.0);
            sp.drill_sec = j.value("drill_sec", 0);
            sp.drill_item_slug = j.value("drill_item_slug", std::string{});
            sp.drill_item_name = j.value("drill_item_name", std::string{});
            sp.drill_icon_slug = j.value("drill_icon_slug", std::string{});
            out.push_back(std::move(sp));
        }
    } catch (...) {
    }
    return out;
}

std::string SerializeSpotsJson(const std::vector<HeistSpot>& spots) {
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& sp : spots) {
        arr.push_back({
            {"spot_type", sp.spot_type},
            {"count", sp.count},
            {"random_count", sp.random_count},
            {"unlock_sec", sp.unlock_sec},
            {"drill_sec", sp.drill_sec},
            {"drill_item_slug", sp.drill_item_slug},
            {"drill_item_name", sp.drill_item_name},
            {"drill_icon_slug", sp.drill_icon_slug},
        });
    }
    return arr.dump();
}

std::vector<HeistLootItem> ParseLootJson(const std::string& raw) {
    std::vector<HeistLootItem> out;
    if (raw.empty() || raw == "[]") return out;
    try {
        const auto arr = nlohmann::json::parse(raw);
        if (!arr.is_array()) return out;
        out.reserve(arr.size());
        for (const auto& j : arr) {
            HeistLootItem li;
            li.item_slug = j.value("item_slug", std::string{});
            li.name = j.value("name", std::string{});
            li.icon_slug = j.value("icon_slug", std::string{});
            li.rarity = j.value("rarity", std::string{"Standard"});
            li.min_qty = j.value("min_qty", 1);
            li.max_qty = j.value("max_qty", 1);
            li.sell_price = j.value("sell_price", 0);
            out.push_back(std::move(li));
        }
    } catch (...) {
    }
    return out;
}

std::string SerializeLootJson(const std::vector<HeistLootItem>& items) {
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& li : items) {
        arr.push_back({
            {"item_slug", li.item_slug},
            {"name", li.name},
            {"icon_slug", li.icon_slug},
            {"rarity", li.rarity},
            {"min_qty", li.min_qty},
            {"max_qty", li.max_qty},
            {"sell_price", li.sell_price},
        });
    }
    return arr.dump();
}

} // namespace

Database::~Database() {
    Close();
}

bool Database::Open(const std::filesystem::path& db_path,
                    const std::filesystem::path& seed_path) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (db_) {
        sqlite3_close(db_);
        db_ = nullptr;
    }
    last_error_.clear();

    std::error_code ec;
    if (db_path.has_parent_path()) {
        std::filesystem::create_directories(db_path.parent_path(), ec);
    }

    const bool db_existed = std::filesystem::exists(db_path, ec);
    const bool has_seed = !seed_path.empty() && std::filesystem::exists(seed_path, ec);
    const bool same_file = db_existed && has_seed &&
        std::filesystem::equivalent(db_path, seed_path, ec);

    if (!db_existed && has_seed) {
        std::filesystem::copy_file(seed_path, db_path,
                                   std::filesystem::copy_options::overwrite_existing, ec);
    }

    const std::string utf8_path = PathToUtf8(db_path);
    const int rc = sqlite3_open_v2(utf8_path.c_str(), &db_,
                                   SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr);
    if (rc != SQLITE_OK || !db_) {
        SetErrorLocked(db_ ? sqlite3_errmsg(db_) : "Failed to open SQLite database");
        if (db_) {
            sqlite3_close(db_);
            db_ = nullptr;
        }
        return false;
    }

    ExecLocked("PRAGMA foreign_keys = ON;");
    ExecLocked("PRAGMA journal_mode = WAL;");
    ExecLocked("PRAGMA busy_timeout = 5000;");

    if (!InitSchemaLocked()) {
        return false;
    }

    // If user DB already existed (different from seed), import or upgrade seed tables when needed
    if (db_existed && has_seed && !same_file) {
        int item_count = 0;
        std::string cur_ver;
        {
            ScopedStmt st(db_, "SELECT COUNT(*) FROM items;");
            if (st && sqlite3_step(st.get()) == SQLITE_ROW) {
                item_count = sqlite3_column_int(st.get(), 0);
            }
        }
        {
            ScopedStmt st(db_, "SELECT value FROM meta WHERE key = 'seed_version' LIMIT 1;");
            if (st && sqlite3_step(st.get()) == SQLITE_ROW) {
                cur_ver = ColText(st.get(), 0);
            }
        }
        if (item_count == 0 || cur_ver != "2.0.0") {
            ImportSeedLocked(seed_path);
        }
    }

    return true;
}

void Database::Close() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (db_) {
        sqlite3_close(db_);
        db_ = nullptr;
    }
}

bool Database::IsOpen() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return db_ != nullptr;
}

std::string Database::LastError() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return last_error_;
}

void Database::SetErrorLocked(const std::string& msg) const {
    last_error_ = msg;
}

bool Database::ExecLocked(const char* sql) {
    if (!db_) {
        SetErrorLocked("Database not open");
        return false;
    }
    char* err = nullptr;
    const int rc = sqlite3_exec(db_, sql, nullptr, nullptr, &err);
    if (rc != SQLITE_OK) {
        SetErrorLocked(err ? err : sqlite3_errmsg(db_));
        if (err) sqlite3_free(err);
        return false;
    }
    return true;
}

bool Database::EnsureColumnLocked(const char* table, const char* col, const char* col_def) {
    std::string pragma = std::string("PRAGMA table_info(") + table + ");";
    ScopedStmt st(db_, pragma.c_str());
    if (!st) return false;
    while (sqlite3_step(st.get()) == SQLITE_ROW) {
        if (ColText(st.get(), 1) == col) {
            return true;
        }
    }
    std::string alter = std::string("ALTER TABLE ") + table + " ADD COLUMN " + col + " " + col_def + ";";
    return ExecLocked(alter.c_str());
}

bool Database::InitSchemaLocked() {
    const char* kSchemaSql = R"SQL(
        CREATE TABLE IF NOT EXISTS items (
            slug TEXT PRIMARY KEY,
            name_en TEXT NOT NULL,
            name_tr TEXT NOT NULL DEFAULT '',
            category TEXT NOT NULL DEFAULT '',
            item_type TEXT NOT NULL DEFAULT '',
            tier TEXT NOT NULL DEFAULT '',
            rarity TEXT NOT NULL DEFAULT 'Standard',
            width INTEGER NOT NULL DEFAULT 1,
            height INTEGER NOT NULL DEFAULT 1,
            stack_size INTEGER NOT NULL DEFAULT 1,
            sell_price INTEGER NOT NULL DEFAULT 0,
            buy_price INTEGER NOT NULL DEFAULT 0,
            value_per_slot REAL NOT NULL DEFAULT 0.0,
            icon_slug TEXT NOT NULL DEFAULT '',
            note_text TEXT NOT NULL DEFAULT '',
            description_text TEXT NOT NULL DEFAULT '',
            stats_json TEXT NOT NULL DEFAULT '[]',
            shipment_tier TEXT NOT NULL DEFAULT '',
            shipment_price INTEGER NOT NULL DEFAULT 0
        );
        CREATE INDEX IF NOT EXISTS idx_items_category ON items(category);
        CREATE INDEX IF NOT EXISTS idx_items_rarity ON items(rarity);
        CREATE INDEX IF NOT EXISTS idx_items_vps ON items(value_per_slot DESC);

        CREATE TABLE IF NOT EXISTS weapons (
            slug TEXT PRIMARY KEY,
            name TEXT NOT NULL,
            damage REAL NOT NULL DEFAULT 0.0,
            headshot_mult REAL NOT NULL DEFAULT 1.0,
            rpm REAL NOT NULL DEFAULT 0.0,
            mag_size INTEGER NOT NULL DEFAULT 0,
            range_m REAL NOT NULL DEFAULT 0.0,
            reload_s REAL NOT NULL DEFAULT 0.0,
            aim_s REAL NOT NULL DEFAULT 0.0,
            draw_s REAL NOT NULL DEFAULT 0.0,
            dps_body REAL NOT NULL DEFAULT 0.0,
            dps_head REAL NOT NULL DEFAULT 0.0,
            ttk_100_body REAL NOT NULL DEFAULT 0.0,
            ttk_100_head REAL NOT NULL DEFAULT 0.0,
            weapon_class TEXT NOT NULL DEFAULT '',
            rarity TEXT NOT NULL DEFAULT 'Standard',
            width INTEGER NOT NULL DEFAULT 1,
            height INTEGER NOT NULL DEFAULT 1,
            sell_price INTEGER NOT NULL DEFAULT 0,
            buy_price INTEGER NOT NULL DEFAULT 0,
            icon_slug TEXT NOT NULL DEFAULT ''
        );

        CREATE TABLE IF NOT EXISTS heists (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            slug TEXT UNIQUE NOT NULL,
            name TEXT NOT NULL,
            heist_type TEXT NOT NULL DEFAULT '',
            description TEXT NOT NULL DEFAULT '',
            map_lat REAL NOT NULL DEFAULT 0.0,
            map_lng REAL NOT NULL DEFAULT 0.0,
            open_seconds INTEGER NOT NULL DEFAULT 0,
            best_find TEXT NOT NULL DEFAULT '',
            potential_value INTEGER NOT NULL DEFAULT 0,
            pinned INTEGER NOT NULL DEFAULT 0,
            drill_count INTEGER NOT NULL DEFAULT 0,
            mini_drill_count INTEGER NOT NULL DEFAULT 0,
            drill_info TEXT NOT NULL DEFAULT '',
            usb_count INTEGER NOT NULL DEFAULT 0,
            usb_info TEXT NOT NULL DEFAULT '',
            camera_count INTEGER NOT NULL DEFAULT 0,
            alarm_count INTEGER NOT NULL DEFAULT 0,
            security_level TEXT NOT NULL DEFAULT 'Low',
            security_summary TEXT NOT NULL DEFAULT '',
            spots_count INTEGER NOT NULL DEFAULT 0,
            random_spots_count INTEGER NOT NULL DEFAULT 0,
            guaranteed_cash_min INTEGER NOT NULL DEFAULT 0,
            guaranteed_cash_max INTEGER NOT NULL DEFAULT 0,
            best_find_slug TEXT NOT NULL DEFAULT '',
            best_find_icon TEXT NOT NULL DEFAULT '',
            best_find_sell INTEGER NOT NULL DEFAULT 0,
            spots_json TEXT NOT NULL DEFAULT '[]',
            guaranteed_loot_json TEXT NOT NULL DEFAULT '[]',
            possible_loot_json TEXT NOT NULL DEFAULT '[]'
        );

        CREATE TABLE IF NOT EXISTS heist_requirements (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            heist_slug TEXT NOT NULL,
            item_slug TEXT NOT NULL,
            name TEXT NOT NULL,
            role TEXT NOT NULL DEFAULT '',
            why_text TEXT NOT NULL DEFAULT '',
            sell_price INTEGER NOT NULL DEFAULT 0,
            barter_summary TEXT NOT NULL DEFAULT '',
            icon_slug TEXT NOT NULL DEFAULT '',
            qty INTEGER NOT NULL DEFAULT 1,
            buy_price INTEGER NOT NULL DEFAULT 0,
            rarity TEXT NOT NULL DEFAULT 'Standard',
            purchase_source TEXT NOT NULL DEFAULT '',
            barter_json TEXT NOT NULL DEFAULT '{}',
            opens_summary TEXT NOT NULL DEFAULT '',
            FOREIGN KEY (heist_slug) REFERENCES heists(slug) ON DELETE CASCADE
        );
        CREATE INDEX IF NOT EXISTS idx_heist_req_slug ON heist_requirements(heist_slug);

        CREATE TABLE IF NOT EXISTS collection_sets (
            id INTEGER PRIMARY KEY,
            external_id TEXT UNIQUE NOT NULL,
            name_en TEXT NOT NULL,
            name_tr TEXT NOT NULL DEFAULT '',
            crate_tier TEXT NOT NULL DEFAULT 'Basic',
            payout_value INTEGER NOT NULL DEFAULT 50000,
            source_note TEXT NOT NULL DEFAULT ''
        );

        CREATE TABLE IF NOT EXISTS collection_items (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            set_id INTEGER NOT NULL,
            item_slug TEXT NOT NULL,
            item_name TEXT NOT NULL,
            required_qty INTEGER NOT NULL DEFAULT 1,
            owned_qty INTEGER NOT NULL DEFAULT 0,
            icon_slug TEXT NOT NULL DEFAULT '',
            UNIQUE(set_id, item_slug),
            FOREIGN KEY (set_id) REFERENCES collection_sets(id) ON DELETE CASCADE
        );
        CREATE INDEX IF NOT EXISTS idx_col_items_set ON collection_items(set_id);

        CREATE TABLE IF NOT EXISTS map_markers (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            map_id TEXT NOT NULL DEFAULT 'looty_bay',
            category TEXT NOT NULL DEFAULT 'heist',
            label_en TEXT NOT NULL,
            label_tr TEXT NOT NULL DEFAULT '',
            x_norm REAL NOT NULL DEFAULT 0.5,
            y_norm REAL NOT NULL DEFAULT 0.5,
            linked_slug TEXT NOT NULL DEFAULT '',
            notes TEXT NOT NULL DEFAULT '',
            user_created INTEGER NOT NULL DEFAULT 0
        );
        CREATE INDEX IF NOT EXISTS idx_markers_map ON map_markers(map_id);

        CREATE TABLE IF NOT EXISTS timers (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            label TEXT NOT NULL,
            category TEXT NOT NULL DEFAULT 'custom',
            duration_sec INTEGER NOT NULL DEFAULT 0,
            remaining_sec INTEGER NOT NULL DEFAULT 0,
            upgrade_level INTEGER NOT NULL DEFAULT 0,
            active INTEGER NOT NULL DEFAULT 0,
            auto_triggered INTEGER NOT NULL DEFAULT 0,
            sound_enabled INTEGER NOT NULL DEFAULT 1
        );

        CREATE TABLE IF NOT EXISTS runs (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            started_at TEXT NOT NULL DEFAULT '',
            ended_at TEXT NOT NULL DEFAULT '',
            duration_sec INTEGER NOT NULL DEFAULT 0,
            outcome TEXT NOT NULL DEFAULT 'InProgress',
            ko_count INTEGER NOT NULL DEFAULT 0,
            death_count INTEGER NOT NULL DEFAULT 0,
            jail_sec INTEGER NOT NULL DEFAULT 0,
            avg_ping INTEGER NOT NULL DEFAULT 0,
            server_region TEXT NOT NULL DEFAULT '',
            estimated_loot_value INTEGER NOT NULL DEFAULT 0,
            clip_path TEXT NOT NULL DEFAULT '',
            notes TEXT NOT NULL DEFAULT ''
        );

        CREATE TABLE IF NOT EXISTS clips (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            run_id INTEGER NOT NULL DEFAULT 0,
            created_at TEXT NOT NULL DEFAULT '',
            file_path TEXT NOT NULL DEFAULT '',
            duration_sec INTEGER NOT NULL DEFAULT 0,
            trigger_reason TEXT NOT NULL DEFAULT '',
            notes TEXT NOT NULL DEFAULT ''
        );

        CREATE TABLE IF NOT EXISTS settings (
            key TEXT PRIMARY KEY,
            value TEXT NOT NULL
        );

        CREATE TABLE IF NOT EXISTS meta (
            key TEXT PRIMARY KEY,
            value TEXT NOT NULL
        );
    )SQL";
    if (!ExecLocked(kSchemaSql)) {
        return false;
    }

    // Safe forward migrations for existing v1.0.0 user DBs
    EnsureColumnLocked("weapons", "icon_slug", "TEXT NOT NULL DEFAULT ''");
    EnsureColumnLocked("collection_items", "icon_slug", "TEXT NOT NULL DEFAULT ''");

    EnsureColumnLocked("heists", "drill_count", "INTEGER NOT NULL DEFAULT 0");
    EnsureColumnLocked("heists", "mini_drill_count", "INTEGER NOT NULL DEFAULT 0");
    EnsureColumnLocked("heists", "drill_info", "TEXT NOT NULL DEFAULT ''");
    EnsureColumnLocked("heists", "usb_count", "INTEGER NOT NULL DEFAULT 0");
    EnsureColumnLocked("heists", "usb_info", "TEXT NOT NULL DEFAULT ''");
    EnsureColumnLocked("heists", "camera_count", "INTEGER NOT NULL DEFAULT 0");
    EnsureColumnLocked("heists", "alarm_count", "INTEGER NOT NULL DEFAULT 0");
    EnsureColumnLocked("heists", "security_level", "TEXT NOT NULL DEFAULT 'Low'");
    EnsureColumnLocked("heists", "security_summary", "TEXT NOT NULL DEFAULT ''");
    EnsureColumnLocked("heists", "spots_count", "INTEGER NOT NULL DEFAULT 0");
    EnsureColumnLocked("heists", "random_spots_count", "INTEGER NOT NULL DEFAULT 0");
    EnsureColumnLocked("heists", "guaranteed_cash_min", "INTEGER NOT NULL DEFAULT 0");
    EnsureColumnLocked("heists", "guaranteed_cash_max", "INTEGER NOT NULL DEFAULT 0");
    EnsureColumnLocked("heists", "best_find_slug", "TEXT NOT NULL DEFAULT ''");
    EnsureColumnLocked("heists", "best_find_icon", "TEXT NOT NULL DEFAULT ''");
    EnsureColumnLocked("heists", "best_find_sell", "INTEGER NOT NULL DEFAULT 0");
    EnsureColumnLocked("heists", "spots_json", "TEXT NOT NULL DEFAULT '[]'");
    EnsureColumnLocked("heists", "guaranteed_loot_json", "TEXT NOT NULL DEFAULT '[]'");
    EnsureColumnLocked("heists", "possible_loot_json", "TEXT NOT NULL DEFAULT '[]'");

    EnsureColumnLocked("heist_requirements", "icon_slug", "TEXT NOT NULL DEFAULT ''");
    EnsureColumnLocked("heist_requirements", "qty", "INTEGER NOT NULL DEFAULT 1");
    EnsureColumnLocked("heist_requirements", "buy_price", "INTEGER NOT NULL DEFAULT 0");
    EnsureColumnLocked("heist_requirements", "rarity", "TEXT NOT NULL DEFAULT 'Standard'");
    EnsureColumnLocked("heist_requirements", "purchase_source", "TEXT NOT NULL DEFAULT ''");
    EnsureColumnLocked("heist_requirements", "barter_json", "TEXT NOT NULL DEFAULT '{}'");
    EnsureColumnLocked("heist_requirements", "opens_summary", "TEXT NOT NULL DEFAULT ''");

    return true;
}

bool Database::ImportSeedLocked(const std::filesystem::path& seed_path) {
    const std::string seed_utf8 = PathToUtf8(seed_path);
    {
        ScopedStmt attach(db_, "ATTACH DATABASE ? AS seed_db;");
        if (!attach) return false;
        sqlite3_bind_text(attach.get(), 1, seed_utf8.c_str(), -1, SQLITE_TRANSIENT);
        if (sqlite3_step(attach.get()) != SQLITE_DONE) {
            SetErrorLocked(sqlite3_errmsg(db_));
            return false;
        }
    }

    const bool ok = ExecLocked(R"SQL(
        BEGIN IMMEDIATE;
        INSERT OR REPLACE INTO items SELECT * FROM seed_db.items;
        INSERT OR REPLACE INTO weapons SELECT * FROM seed_db.weapons;

        INSERT INTO heists (
            slug, name, heist_type, description, map_lat, map_lng,
            open_seconds, best_find, potential_value, pinned,
            drill_count, mini_drill_count, drill_info, usb_count, usb_info,
            camera_count, alarm_count, security_level, security_summary,
            spots_count, random_spots_count, guaranteed_cash_min, guaranteed_cash_max,
            best_find_slug, best_find_icon, best_find_sell,
            spots_json, guaranteed_loot_json, possible_loot_json
        )
        SELECT slug, name, heist_type, description, map_lat, map_lng,
               open_seconds, best_find, potential_value, pinned,
               drill_count, mini_drill_count, drill_info, usb_count, usb_info,
               camera_count, alarm_count, security_level, security_summary,
               spots_count, random_spots_count, guaranteed_cash_min, guaranteed_cash_max,
               best_find_slug, best_find_icon, best_find_sell,
               spots_json, guaranteed_loot_json, possible_loot_json
        FROM seed_db.heists
        ON CONFLICT(slug) DO UPDATE SET
            name = excluded.name,
            heist_type = excluded.heist_type,
            description = excluded.description,
            map_lat = excluded.map_lat,
            map_lng = excluded.map_lng,
            open_seconds = excluded.open_seconds,
            best_find = excluded.best_find,
            potential_value = excluded.potential_value,
            drill_count = excluded.drill_count,
            mini_drill_count = excluded.mini_drill_count,
            drill_info = excluded.drill_info,
            usb_count = excluded.usb_count,
            usb_info = excluded.usb_info,
            camera_count = excluded.camera_count,
            alarm_count = excluded.alarm_count,
            security_level = excluded.security_level,
            security_summary = excluded.security_summary,
            spots_count = excluded.spots_count,
            random_spots_count = excluded.random_spots_count,
            guaranteed_cash_min = excluded.guaranteed_cash_min,
            guaranteed_cash_max = excluded.guaranteed_cash_max,
            best_find_slug = excluded.best_find_slug,
            best_find_icon = excluded.best_find_icon,
            best_find_sell = excluded.best_find_sell,
            spots_json = excluded.spots_json,
            guaranteed_loot_json = excluded.guaranteed_loot_json,
            possible_loot_json = excluded.possible_loot_json;

        DELETE FROM heist_requirements;
        INSERT INTO heist_requirements (
            heist_slug, item_slug, name, role, why_text, sell_price, barter_summary,
            icon_slug, qty, buy_price, rarity, purchase_source, barter_json, opens_summary
        )
        SELECT heist_slug, item_slug, name, role, why_text, sell_price, barter_summary,
               icon_slug, qty, buy_price, rarity, purchase_source, barter_json, opens_summary
        FROM seed_db.heist_requirements;

        INSERT OR IGNORE INTO collection_sets SELECT * FROM seed_db.collection_sets;
        INSERT INTO collection_items (set_id, item_slug, item_name, required_qty, owned_qty, icon_slug)
        SELECT set_id, item_slug, item_name, required_qty, owned_qty, icon_slug FROM seed_db.collection_items
        ON CONFLICT(set_id, item_slug) DO UPDATE SET
            item_name = excluded.item_name,
            required_qty = excluded.required_qty,
            icon_slug = excluded.icon_slug;

        DELETE FROM map_markers WHERE user_created = 0;
        INSERT INTO map_markers (map_id, category, label_en, label_tr, x_norm, y_norm, linked_slug, notes, user_created)
            SELECT map_id, category, label_en, label_tr, x_norm, y_norm, linked_slug, notes, user_created
            FROM seed_db.map_markers WHERE user_created = 0;

        INSERT OR IGNORE INTO settings SELECT * FROM seed_db.settings;
        INSERT OR REPLACE INTO meta SELECT * FROM seed_db.meta;
        COMMIT;
    )SQL");

    if (!ok) {
        ExecLocked("ROLLBACK;");
    }
    ExecLocked("DETACH DATABASE seed_db;");
    return ok;
}

// ============================================================
// Items
// ============================================================

std::vector<Item> Database::GetAllItems() const {
    return SearchItems({}, {}, {});
}

std::optional<Item> Database::GetItemBySlug(const std::string& slug) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return std::nullopt;

    ScopedStmt st(db_, R"SQL(
        SELECT slug, name_en, name_tr, category, item_type, tier, rarity,
               width, height, stack_size, sell_price, buy_price, value_per_slot,
               icon_slug, note_text, description_text, stats_json,
               shipment_tier, shipment_price
        FROM items WHERE slug = ? LIMIT 1;
    )SQL");
    if (!st) return std::nullopt;
    sqlite3_bind_text(st.get(), 1, slug.c_str(), -1, SQLITE_TRANSIENT);
    if (sqlite3_step(st.get()) != SQLITE_ROW) return std::nullopt;

    Item it;
    it.slug = ColText(st.get(), 0);
    it.name_en = ColText(st.get(), 1);
    it.name_tr = ColText(st.get(), 2);
    it.category = ColText(st.get(), 3);
    it.item_type = ColText(st.get(), 4);
    it.tier = ColText(st.get(), 5);
    it.rarity = ColText(st.get(), 6);
    it.width = sqlite3_column_int(st.get(), 7);
    it.height = sqlite3_column_int(st.get(), 8);
    it.stack_size = sqlite3_column_int(st.get(), 9);
    it.sell_price = sqlite3_column_int(st.get(), 10);
    it.buy_price = sqlite3_column_int(st.get(), 11);
    it.value_per_slot = sqlite3_column_double(st.get(), 12);
    it.icon_slug = ColText(st.get(), 13);
    it.note_text = ColText(st.get(), 14);
    it.description_text = ColText(st.get(), 15);
    it.stats_json = ColText(st.get(), 16);
    it.shipment_tier = ColText(st.get(), 17);
    it.shipment_price = sqlite3_column_int(st.get(), 18);
    return it;
}

std::vector<Item> Database::SearchItems(const std::string& query,
                                        const std::string& category,
                                        const std::string& rarity) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<Item> result;
    if (!db_) return result;

    std::string sql = R"SQL(
        SELECT slug, name_en, name_tr, category, item_type, tier, rarity,
               width, height, stack_size, sell_price, buy_price, value_per_slot,
               icon_slug, note_text, description_text, stats_json,
               shipment_tier, shipment_price
        FROM items WHERE 1=1
    )SQL";
    if (!query.empty()) {
        sql += " AND (LOWER(name_en) LIKE ? OR LOWER(name_tr) LIKE ? OR LOWER(slug) LIKE ? OR LOWER(item_type) LIKE ?)";
    }
    if (!category.empty()) {
        sql += " AND category = ?";
    }
    if (!rarity.empty()) {
        sql += " AND rarity = ?";
    }
    sql += " ORDER BY value_per_slot DESC, name_en ASC;";

    ScopedStmt st(db_, sql.c_str());
    if (!st) return result;

    int bind_idx = 1;
    std::string like_pattern;
    if (!query.empty()) {
        like_pattern = "%" + ToLowerAscii(query) + "%";
        for (int i = 0; i < 4; ++i) {
            sqlite3_bind_text(st.get(), bind_idx++, like_pattern.c_str(), -1, SQLITE_TRANSIENT);
        }
    }
    if (!category.empty()) {
        sqlite3_bind_text(st.get(), bind_idx++, category.c_str(), -1, SQLITE_TRANSIENT);
    }
    if (!rarity.empty()) {
        sqlite3_bind_text(st.get(), bind_idx++, rarity.c_str(), -1, SQLITE_TRANSIENT);
    }

    while (sqlite3_step(st.get()) == SQLITE_ROW) {
        Item it;
        it.slug = ColText(st.get(), 0);
        it.name_en = ColText(st.get(), 1);
        it.name_tr = ColText(st.get(), 2);
        it.category = ColText(st.get(), 3);
        it.item_type = ColText(st.get(), 4);
        it.tier = ColText(st.get(), 5);
        it.rarity = ColText(st.get(), 6);
        it.width = sqlite3_column_int(st.get(), 7);
        it.height = sqlite3_column_int(st.get(), 8);
        it.stack_size = sqlite3_column_int(st.get(), 9);
        it.sell_price = sqlite3_column_int(st.get(), 10);
        it.buy_price = sqlite3_column_int(st.get(), 11);
        it.value_per_slot = sqlite3_column_double(st.get(), 12);
        it.icon_slug = ColText(st.get(), 13);
        it.note_text = ColText(st.get(), 14);
        it.description_text = ColText(st.get(), 15);
        it.stats_json = ColText(st.get(), 16);
        it.shipment_tier = ColText(st.get(), 17);
        it.shipment_price = sqlite3_column_int(st.get(), 18);
        result.push_back(std::move(it));
    }
    return result;
}

std::vector<std::string> Database::GetItemCategories() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<std::string> cats;
    if (!db_) return cats;
    ScopedStmt st(db_, "SELECT DISTINCT category FROM items WHERE category <> '' ORDER BY category ASC;");
    if (!st) return cats;
    while (sqlite3_step(st.get()) == SQLITE_ROW) {
        cats.push_back(ColText(st.get(), 0));
    }
    return cats;
}

std::vector<std::string> Database::GetItemRarities() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<std::string> rarities;
    if (!db_) return rarities;
    ScopedStmt st(db_, "SELECT DISTINCT rarity FROM items WHERE rarity <> '' ORDER BY rarity ASC;");
    if (!st) return rarities;
    while (sqlite3_step(st.get()) == SQLITE_ROW) {
        rarities.push_back(ColText(st.get(), 0));
    }
    return rarities;
}

bool Database::UpsertItems(const std::vector<Item>& items) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return false;
    if (!ExecLocked("BEGIN IMMEDIATE;")) return false;

    ScopedStmt st(db_, R"SQL(
        INSERT INTO items (
            slug, name_en, name_tr, category, item_type, tier, rarity,
            width, height, stack_size, sell_price, buy_price, value_per_slot,
            icon_slug, note_text, description_text, stats_json,
            shipment_tier, shipment_price
        ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
        ON CONFLICT(slug) DO UPDATE SET
            name_en = excluded.name_en,
            name_tr = CASE WHEN excluded.name_tr <> '' THEN excluded.name_tr ELSE items.name_tr END,
            category = excluded.category,
            item_type = excluded.item_type,
            tier = excluded.tier,
            rarity = excluded.rarity,
            width = excluded.width,
            height = excluded.height,
            stack_size = excluded.stack_size,
            sell_price = excluded.sell_price,
            buy_price = excluded.buy_price,
            value_per_slot = excluded.value_per_slot,
            icon_slug = excluded.icon_slug,
            note_text = excluded.note_text,
            description_text = excluded.description_text,
            stats_json = excluded.stats_json,
            shipment_tier = excluded.shipment_tier,
            shipment_price = excluded.shipment_price;
    )SQL");
    if (!st) {
        ExecLocked("ROLLBACK;");
        return false;
    }

    for (const auto& it : items) {
        sqlite3_reset(st.get());
        sqlite3_clear_bindings(st.get());
        const double vps = (it.value_per_slot > 0.0)
            ? it.value_per_slot
            : calc::ComputeValuePerSlot(it.sell_price, it.width, it.height);

        sqlite3_bind_text(st.get(), 1, it.slug.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st.get(), 2, it.name_en.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st.get(), 3, it.name_tr.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st.get(), 4, it.category.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st.get(), 5, it.item_type.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st.get(), 6, it.tier.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st.get(), 7, it.rarity.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(st.get(), 8, std::max(1, it.width));
        sqlite3_bind_int(st.get(), 9, std::max(1, it.height));
        sqlite3_bind_int(st.get(), 10, std::max(1, it.stack_size));
        sqlite3_bind_int(st.get(), 11, it.sell_price);
        sqlite3_bind_int(st.get(), 12, it.buy_price);
        sqlite3_bind_double(st.get(), 13, vps);
        sqlite3_bind_text(st.get(), 14, it.icon_slug.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st.get(), 15, it.note_text.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st.get(), 16, it.description_text.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st.get(), 17, it.stats_json.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st.get(), 18, it.shipment_tier.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(st.get(), 19, it.shipment_price);

        if (sqlite3_step(st.get()) != SQLITE_DONE) {
            SetErrorLocked(sqlite3_errmsg(db_));
            ExecLocked("ROLLBACK;");
            return false;
        }
    }
    return ExecLocked("COMMIT;");
}

int Database::GetItemCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return 0;
    ScopedStmt st(db_, "SELECT COUNT(*) FROM items;");
    return (st && sqlite3_step(st.get()) == SQLITE_ROW) ? sqlite3_column_int(st.get(), 0) : 0;
}

// ============================================================
// Weapons
// ============================================================

std::vector<WeaponStats> Database::GetAllWeapons() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<WeaponStats> out;
    if (!db_) return out;

    ScopedStmt st(db_, R"SQL(
        SELECT w.slug, w.name, w.damage, w.headshot_mult, w.rpm, w.mag_size, w.range_m,
               w.reload_s, w.aim_s, w.draw_s, w.dps_body, w.dps_head, w.ttk_100_body, w.ttk_100_head,
               w.weapon_class, w.rarity, w.width, w.height, w.sell_price, w.buy_price,
               CASE WHEN w.icon_slug <> '' THEN w.icon_slug ELSE COALESCE(i.icon_slug, '') END
        FROM weapons w
        LEFT JOIN items i ON i.slug = w.slug
        ORDER BY w.dps_body DESC, w.name ASC;
    )SQL");
    if (!st) return out;

    while (sqlite3_step(st.get()) == SQLITE_ROW) {
        WeaponStats w;
        w.slug = ColText(st.get(), 0);
        w.name = ColText(st.get(), 1);
        w.damage = sqlite3_column_double(st.get(), 2);
        w.headshot_mult = sqlite3_column_double(st.get(), 3);
        w.rpm = sqlite3_column_double(st.get(), 4);
        w.mag_size = sqlite3_column_int(st.get(), 5);
        w.range_m = sqlite3_column_double(st.get(), 6);
        w.reload_s = sqlite3_column_double(st.get(), 7);
        w.aim_s = sqlite3_column_double(st.get(), 8);
        w.draw_s = sqlite3_column_double(st.get(), 9);
        w.dps_body = sqlite3_column_double(st.get(), 10);
        w.dps_head = sqlite3_column_double(st.get(), 11);
        w.ttk_100_body = sqlite3_column_double(st.get(), 12);
        w.ttk_100_head = sqlite3_column_double(st.get(), 13);
        w.weapon_class = ColText(st.get(), 14);
        w.rarity = ColText(st.get(), 15);
        w.width = sqlite3_column_int(st.get(), 16);
        w.height = sqlite3_column_int(st.get(), 17);
        w.sell_price = sqlite3_column_int(st.get(), 18);
        w.buy_price = sqlite3_column_int(st.get(), 19);
        w.icon_slug = ColText(st.get(), 20);
        out.push_back(std::move(w));
    }
    return out;
}

std::optional<WeaponStats> Database::GetWeaponBySlug(const std::string& slug) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return std::nullopt;

    ScopedStmt st(db_, R"SQL(
        SELECT w.slug, w.name, w.damage, w.headshot_mult, w.rpm, w.mag_size, w.range_m,
               w.reload_s, w.aim_s, w.draw_s, w.dps_body, w.dps_head, w.ttk_100_body, w.ttk_100_head,
               w.weapon_class, w.rarity, w.width, w.height, w.sell_price, w.buy_price,
               CASE WHEN w.icon_slug <> '' THEN w.icon_slug ELSE COALESCE(i.icon_slug, '') END
        FROM weapons w
        LEFT JOIN items i ON i.slug = w.slug
        WHERE w.slug = ? LIMIT 1;
    )SQL");
    if (!st) return std::nullopt;
    sqlite3_bind_text(st.get(), 1, slug.c_str(), -1, SQLITE_TRANSIENT);
    if (sqlite3_step(st.get()) != SQLITE_ROW) return std::nullopt;

    WeaponStats w;
    w.slug = ColText(st.get(), 0);
    w.name = ColText(st.get(), 1);
    w.damage = sqlite3_column_double(st.get(), 2);
    w.headshot_mult = sqlite3_column_double(st.get(), 3);
    w.rpm = sqlite3_column_double(st.get(), 4);
    w.mag_size = sqlite3_column_int(st.get(), 5);
    w.range_m = sqlite3_column_double(st.get(), 6);
    w.reload_s = sqlite3_column_double(st.get(), 7);
    w.aim_s = sqlite3_column_double(st.get(), 8);
    w.draw_s = sqlite3_column_double(st.get(), 9);
    w.dps_body = sqlite3_column_double(st.get(), 10);
    w.dps_head = sqlite3_column_double(st.get(), 11);
    w.ttk_100_body = sqlite3_column_double(st.get(), 12);
    w.ttk_100_head = sqlite3_column_double(st.get(), 13);
    w.weapon_class = ColText(st.get(), 14);
    w.rarity = ColText(st.get(), 15);
    w.width = sqlite3_column_int(st.get(), 16);
    w.height = sqlite3_column_int(st.get(), 17);
    w.sell_price = sqlite3_column_int(st.get(), 18);
    w.buy_price = sqlite3_column_int(st.get(), 19);
    w.icon_slug = ColText(st.get(), 20);
    return w;
}

bool Database::UpsertWeapons(const std::vector<WeaponStats>& weapons) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return false;
    if (!ExecLocked("BEGIN IMMEDIATE;")) return false;

    ScopedStmt st(db_, R"SQL(
        INSERT OR REPLACE INTO weapons (
            slug, name, damage, headshot_mult, rpm, mag_size, range_m,
            reload_s, aim_s, draw_s, dps_body, dps_head, ttk_100_body, ttk_100_head,
            weapon_class, rarity, width, height, sell_price, buy_price, icon_slug
        ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?);
    )SQL");
    if (!st) {
        ExecLocked("ROLLBACK;");
        return false;
    }

    for (auto w : weapons) {
        if (w.dps_body <= 0.0 && w.damage > 0.0 && w.rpm > 0.0) {
            calc::ComputeWeaponMetrics(w);
        }
        sqlite3_reset(st.get());
        sqlite3_clear_bindings(st.get());
        sqlite3_bind_text(st.get(), 1, w.slug.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st.get(), 2, w.name.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_double(st.get(), 3, w.damage);
        sqlite3_bind_double(st.get(), 4, w.headshot_mult);
        sqlite3_bind_double(st.get(), 5, w.rpm);
        sqlite3_bind_int(st.get(), 6, w.mag_size);
        sqlite3_bind_double(st.get(), 7, w.range_m);
        sqlite3_bind_double(st.get(), 8, w.reload_s);
        sqlite3_bind_double(st.get(), 9, w.aim_s);
        sqlite3_bind_double(st.get(), 10, w.draw_s);
        sqlite3_bind_double(st.get(), 11, w.dps_body);
        sqlite3_bind_double(st.get(), 12, w.dps_head);
        sqlite3_bind_double(st.get(), 13, w.ttk_100_body);
        sqlite3_bind_double(st.get(), 14, w.ttk_100_head);
        sqlite3_bind_text(st.get(), 15, w.weapon_class.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st.get(), 16, w.rarity.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(st.get(), 17, std::max(1, w.width));
        sqlite3_bind_int(st.get(), 18, std::max(1, w.height));
        sqlite3_bind_int(st.get(), 19, w.sell_price);
        sqlite3_bind_int(st.get(), 20, w.buy_price);
        sqlite3_bind_text(st.get(), 21, w.icon_slug.c_str(), -1, SQLITE_TRANSIENT);

        if (sqlite3_step(st.get()) != SQLITE_DONE) {
            SetErrorLocked(sqlite3_errmsg(db_));
            ExecLocked("ROLLBACK;");
            return false;
        }
    }
    return ExecLocked("COMMIT;");
}

int Database::GetWeaponCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return 0;
    ScopedStmt st(db_, "SELECT COUNT(*) FROM weapons;");
    return (st && sqlite3_step(st.get()) == SQLITE_ROW) ? sqlite3_column_int(st.get(), 0) : 0;
}

// ============================================================
// Heists
// ============================================================

std::vector<Heist> Database::GetAllHeists() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<Heist> heists;
    if (!db_) return heists;

    std::unordered_map<std::string, size_t> slug_to_idx;
    {
        ScopedStmt st(db_, R"SQL(
            SELECT id, slug, name, heist_type, description, map_lat, map_lng,
                   open_seconds, best_find, potential_value, pinned,
                   drill_count, mini_drill_count, drill_info, usb_count, usb_info,
                   camera_count, alarm_count, security_level, security_summary,
                   spots_count, random_spots_count, guaranteed_cash_min, guaranteed_cash_max,
                   best_find_slug, best_find_icon, best_find_sell,
                   spots_json, guaranteed_loot_json, possible_loot_json
            FROM heists ORDER BY potential_value DESC, name ASC;
        )SQL");
        if (!st) return heists;
        while (sqlite3_step(st.get()) == SQLITE_ROW) {
            Heist h;
            h.id = sqlite3_column_int(st.get(), 0);
            h.slug = ColText(st.get(), 1);
            h.name = ColText(st.get(), 2);
            h.heist_type = ColText(st.get(), 3);
            h.description = ColText(st.get(), 4);
            h.map_lat = sqlite3_column_double(st.get(), 5);
            h.map_lng = sqlite3_column_double(st.get(), 6);
            h.open_seconds = sqlite3_column_int(st.get(), 7);
            h.best_find = ColText(st.get(), 8);
            h.potential_value = sqlite3_column_int(st.get(), 9);
            h.pinned = sqlite3_column_int(st.get(), 10) != 0;

            h.drill_count = sqlite3_column_int(st.get(), 11);
            h.mini_drill_count = sqlite3_column_int(st.get(), 12);
            h.drill_info = ColText(st.get(), 13);
            h.usb_count = sqlite3_column_int(st.get(), 14);
            h.usb_info = ColText(st.get(), 15);
            h.camera_count = sqlite3_column_int(st.get(), 16);
            h.alarm_count = sqlite3_column_int(st.get(), 17);
            h.security_level = ColText(st.get(), 18);
            h.security_summary = ColText(st.get(), 19);
            h.spots_count = sqlite3_column_int(st.get(), 20);
            h.random_spots_count = sqlite3_column_int(st.get(), 21);
            h.guaranteed_cash_min = sqlite3_column_int(st.get(), 22);
            h.guaranteed_cash_max = sqlite3_column_int(st.get(), 23);
            h.best_find_slug = ColText(st.get(), 24);
            h.best_find_icon = ColText(st.get(), 25);
            h.best_find_sell = sqlite3_column_int(st.get(), 26);
            h.spots_json = ColText(st.get(), 27);
            h.guaranteed_loot_json = ColText(st.get(), 28);
            h.possible_loot_json = ColText(st.get(), 29);

            h.spots = ParseSpotsJson(h.spots_json);
            h.guaranteed_loot = ParseLootJson(h.guaranteed_loot_json);
            h.possible_loot = ParseLootJson(h.possible_loot_json);

            slug_to_idx[h.slug] = heists.size();
            heists.push_back(std::move(h));
        }
    }

    {
        ScopedStmt st(db_, R"SQL(
            SELECT hr.heist_slug, hr.item_slug, hr.name, hr.role, hr.why_text,
                   hr.sell_price, hr.barter_summary,
                   CASE WHEN hr.icon_slug <> '' THEN hr.icon_slug ELSE COALESCE(i.icon_slug, '') END,
                   hr.qty, hr.buy_price, hr.rarity, hr.purchase_source, hr.barter_json, hr.opens_summary
            FROM heist_requirements hr
            LEFT JOIN items i ON i.slug = hr.item_slug
            ORDER BY hr.id ASC;
        )SQL");
        if (st) {
            while (sqlite3_step(st.get()) == SQLITE_ROW) {
                const std::string hslug = ColText(st.get(), 0);
                auto it = slug_to_idx.find(hslug);
                if (it == slug_to_idx.end()) continue;
                HeistRequirement req;
                req.item_slug = ColText(st.get(), 1);
                req.name = ColText(st.get(), 2);
                req.role = ColText(st.get(), 3);
                req.why_text = ColText(st.get(), 4);
                req.sell_price = sqlite3_column_int(st.get(), 5);
                req.barter_summary = ColText(st.get(), 6);
                req.icon_slug = ColText(st.get(), 7);
                req.qty = std::max(1, sqlite3_column_int(st.get(), 8));
                req.buy_price = sqlite3_column_int(st.get(), 9);
                req.rarity = ColText(st.get(), 10);
                req.purchase_source = ColText(st.get(), 11);
                req.barter_json = ColText(st.get(), 12);
                req.opens_summary = ColText(st.get(), 13);
                heists[it->second].requirements.push_back(std::move(req));
            }
        }
    }
    return heists;
}

std::optional<Heist> Database::GetHeistBySlug(const std::string& slug) const {
    const auto all = GetAllHeists();
    for (const auto& h : all) {
        if (h.slug == slug) return h;
    }
    return std::nullopt;
}

bool Database::UpsertHeists(const std::vector<Heist>& heists) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return false;
    if (!ExecLocked("BEGIN IMMEDIATE;")) return false;

    ScopedStmt st_heist(db_, R"SQL(
        INSERT INTO heists (
            slug, name, heist_type, description, map_lat, map_lng,
            open_seconds, best_find, potential_value, pinned,
            drill_count, mini_drill_count, drill_info, usb_count, usb_info,
            camera_count, alarm_count, security_level, security_summary,
            spots_count, random_spots_count, guaranteed_cash_min, guaranteed_cash_max,
            best_find_slug, best_find_icon, best_find_sell,
            spots_json, guaranteed_loot_json, possible_loot_json
        ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
        ON CONFLICT(slug) DO UPDATE SET
            name = excluded.name,
            heist_type = excluded.heist_type,
            description = excluded.description,
            map_lat = excluded.map_lat,
            map_lng = excluded.map_lng,
            open_seconds = excluded.open_seconds,
            best_find = excluded.best_find,
            potential_value = excluded.potential_value,
            drill_count = excluded.drill_count,
            mini_drill_count = excluded.mini_drill_count,
            drill_info = excluded.drill_info,
            usb_count = excluded.usb_count,
            usb_info = excluded.usb_info,
            camera_count = excluded.camera_count,
            alarm_count = excluded.alarm_count,
            security_level = excluded.security_level,
            security_summary = excluded.security_summary,
            spots_count = excluded.spots_count,
            random_spots_count = excluded.random_spots_count,
            guaranteed_cash_min = excluded.guaranteed_cash_min,
            guaranteed_cash_max = excluded.guaranteed_cash_max,
            best_find_slug = excluded.best_find_slug,
            best_find_icon = excluded.best_find_icon,
            best_find_sell = excluded.best_find_sell,
            spots_json = excluded.spots_json,
            guaranteed_loot_json = excluded.guaranteed_loot_json,
            possible_loot_json = excluded.possible_loot_json;
    )SQL");

    ScopedStmt st_del_req(db_, "DELETE FROM heist_requirements WHERE heist_slug = ?;");
    ScopedStmt st_ins_req(db_, R"SQL(
        INSERT INTO heist_requirements (
            heist_slug, item_slug, name, role, why_text, sell_price, barter_summary,
            icon_slug, qty, buy_price, rarity, purchase_source, barter_json, opens_summary
        ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?);
    )SQL");

    if (!st_heist || !st_del_req || !st_ins_req) {
        ExecLocked("ROLLBACK;");
        return false;
    }

    for (const auto& h : heists) {
        const std::string spots_j = !h.spots_json.empty() ? h.spots_json : SerializeSpotsJson(h.spots);
        const std::string guar_j = !h.guaranteed_loot_json.empty() ? h.guaranteed_loot_json : SerializeLootJson(h.guaranteed_loot);
        const std::string poss_j = !h.possible_loot_json.empty() ? h.possible_loot_json : SerializeLootJson(h.possible_loot);

        sqlite3_reset(st_heist.get());
        sqlite3_clear_bindings(st_heist.get());
        sqlite3_bind_text(st_heist.get(), 1, h.slug.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st_heist.get(), 2, h.name.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st_heist.get(), 3, h.heist_type.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st_heist.get(), 4, h.description.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_double(st_heist.get(), 5, h.map_lat);
        sqlite3_bind_double(st_heist.get(), 6, h.map_lng);
        sqlite3_bind_int(st_heist.get(), 7, h.open_seconds);
        sqlite3_bind_text(st_heist.get(), 8, h.best_find.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(st_heist.get(), 9, h.potential_value);
        sqlite3_bind_int(st_heist.get(), 10, h.pinned ? 1 : 0);

        sqlite3_bind_int(st_heist.get(), 11, h.drill_count);
        sqlite3_bind_int(st_heist.get(), 12, h.mini_drill_count);
        sqlite3_bind_text(st_heist.get(), 13, h.drill_info.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(st_heist.get(), 14, h.usb_count);
        sqlite3_bind_text(st_heist.get(), 15, h.usb_info.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(st_heist.get(), 16, h.camera_count);
        sqlite3_bind_int(st_heist.get(), 17, h.alarm_count);
        sqlite3_bind_text(st_heist.get(), 18, h.security_level.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st_heist.get(), 19, h.security_summary.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(st_heist.get(), 20, h.spots_count);
        sqlite3_bind_int(st_heist.get(), 21, h.random_spots_count);
        sqlite3_bind_int(st_heist.get(), 22, h.guaranteed_cash_min);
        sqlite3_bind_int(st_heist.get(), 23, h.guaranteed_cash_max);
        sqlite3_bind_text(st_heist.get(), 24, h.best_find_slug.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st_heist.get(), 25, h.best_find_icon.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(st_heist.get(), 26, h.best_find_sell);
        sqlite3_bind_text(st_heist.get(), 27, spots_j.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st_heist.get(), 28, guar_j.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st_heist.get(), 29, poss_j.c_str(), -1, SQLITE_TRANSIENT);

        if (sqlite3_step(st_heist.get()) != SQLITE_DONE) {
            SetErrorLocked(sqlite3_errmsg(db_));
            ExecLocked("ROLLBACK;");
            return false;
        }

        sqlite3_reset(st_del_req.get());
        sqlite3_clear_bindings(st_del_req.get());
        sqlite3_bind_text(st_del_req.get(), 1, h.slug.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_step(st_del_req.get());

        for (const auto& req : h.requirements) {
            sqlite3_reset(st_ins_req.get());
            sqlite3_clear_bindings(st_ins_req.get());
            sqlite3_bind_text(st_ins_req.get(), 1, h.slug.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(st_ins_req.get(), 2, req.item_slug.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(st_ins_req.get(), 3, req.name.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(st_ins_req.get(), 4, req.role.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(st_ins_req.get(), 5, req.why_text.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_int(st_ins_req.get(), 6, req.sell_price);
            sqlite3_bind_text(st_ins_req.get(), 7, req.barter_summary.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(st_ins_req.get(), 8, req.icon_slug.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_int(st_ins_req.get(), 9, std::max(1, req.qty));
            sqlite3_bind_int(st_ins_req.get(), 10, req.buy_price);
            sqlite3_bind_text(st_ins_req.get(), 11, req.rarity.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(st_ins_req.get(), 12, req.purchase_source.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(st_ins_req.get(), 13, req.barter_json.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(st_ins_req.get(), 14, req.opens_summary.c_str(), -1, SQLITE_TRANSIENT);
            if (sqlite3_step(st_ins_req.get()) != SQLITE_DONE) {
                SetErrorLocked(sqlite3_errmsg(db_));
                ExecLocked("ROLLBACK;");
                return false;
            }
        }
    }

    return ExecLocked("COMMIT;");
}

bool Database::SetHeistPinned(const std::string& heist_slug, bool pinned) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return false;
    ScopedStmt st(db_, "UPDATE heists SET pinned = ? WHERE slug = ?;");
    if (!st) return false;
    sqlite3_bind_int(st.get(), 1, pinned ? 1 : 0);
    sqlite3_bind_text(st.get(), 2, heist_slug.c_str(), -1, SQLITE_TRANSIENT);
    return sqlite3_step(st.get()) == SQLITE_DONE;
}

std::unordered_set<std::string> Database::GetPinnedHeistSlugs() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::unordered_set<std::string> slugs;
    if (!db_) return slugs;
    ScopedStmt st(db_, "SELECT slug FROM heists WHERE pinned = 1;");
    if (!st) return slugs;
    while (sqlite3_step(st.get()) == SQLITE_ROW) {
        slugs.insert(ColText(st.get(), 0));
    }
    return slugs;
}

std::unordered_set<std::string> Database::GetPinnedHeistRequirementSlugs() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::unordered_set<std::string> slugs;
    if (!db_) return slugs;
    ScopedStmt st(db_, R"SQL(
        SELECT DISTINCT hr.item_slug
        FROM heist_requirements hr
        JOIN heists h ON h.slug = hr.heist_slug
        WHERE h.pinned = 1;
    )SQL");
    if (!st) return slugs;
    while (sqlite3_step(st.get()) == SQLITE_ROW) {
        slugs.insert(ColText(st.get(), 0));
    }
    return slugs;
}

int Database::GetHeistCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return 0;
    ScopedStmt st(db_, "SELECT COUNT(*) FROM heists;");
    return (st && sqlite3_step(st.get()) == SQLITE_ROW) ? sqlite3_column_int(st.get(), 0) : 0;
}

// ============================================================
// Collections
// ============================================================

std::vector<CollectionSet> Database::GetAllCollections() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<CollectionSet> sets;
    if (!db_) return sets;

    std::unordered_map<int, size_t> id_to_idx;
    {
        ScopedStmt st(db_, R"SQL(
            SELECT id, name_en, name_tr, crate_tier, payout_value, source_note
            FROM collection_sets ORDER BY payout_value DESC, id ASC;
        )SQL");
        if (!st) return sets;
        while (sqlite3_step(st.get()) == SQLITE_ROW) {
            CollectionSet s;
            s.id = sqlite3_column_int(st.get(), 0);
            s.name_en = ColText(st.get(), 1);
            s.name_tr = ColText(st.get(), 2);
            s.crate_tier = ColText(st.get(), 3);
            s.payout_value = sqlite3_column_int(st.get(), 4);
            s.source_note = ColText(st.get(), 5);
            id_to_idx[s.id] = sets.size();
            sets.push_back(std::move(s));
        }
    }

    {
        ScopedStmt st(db_, R"SQL(
            SELECT ci.set_id, ci.item_slug, ci.item_name, ci.required_qty, ci.owned_qty,
                   CASE WHEN ci.icon_slug <> '' THEN ci.icon_slug ELSE COALESCE(i.icon_slug, '') END
            FROM collection_items ci
            LEFT JOIN items i ON i.slug = ci.item_slug
            ORDER BY ci.id ASC;
        )SQL");
        if (st) {
            while (sqlite3_step(st.get()) == SQLITE_ROW) {
                const int sid = sqlite3_column_int(st.get(), 0);
                auto it = id_to_idx.find(sid);
                if (it == id_to_idx.end()) continue;
                CollectionItemReq item;
                item.item_slug = ColText(st.get(), 1);
                item.item_name = ColText(st.get(), 2);
                item.required_qty = sqlite3_column_int(st.get(), 3);
                item.owned_qty = sqlite3_column_int(st.get(), 4);
                item.icon_slug = ColText(st.get(), 5);
                sets[it->second].items.push_back(std::move(item));
            }
        }
    }
    return sets;
}

bool Database::UpsertCollections(const std::vector<CollectionSet>& sets) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return false;
    if (!ExecLocked("BEGIN IMMEDIATE;")) return false;

    ScopedStmt st_set(db_, R"SQL(
        INSERT INTO collection_sets (id, external_id, name_en, name_tr, crate_tier, payout_value, source_note)
        VALUES (?, ?, ?, ?, ?, ?, ?)
        ON CONFLICT(id) DO UPDATE SET
            name_en = excluded.name_en,
            name_tr = excluded.name_tr,
            crate_tier = excluded.crate_tier,
            payout_value = excluded.payout_value,
            source_note = excluded.source_note;
    )SQL");
    ScopedStmt st_item(db_, R"SQL(
        INSERT INTO collection_items (set_id, item_slug, item_name, required_qty, owned_qty, icon_slug)
        VALUES (?, ?, ?, ?, ?, ?)
        ON CONFLICT(set_id, item_slug) DO UPDATE SET
            item_name = excluded.item_name,
            required_qty = excluded.required_qty,
            icon_slug = CASE WHEN excluded.icon_slug <> '' THEN excluded.icon_slug ELSE collection_items.icon_slug END;
    )SQL");

    if (!st_set || !st_item) {
        ExecLocked("ROLLBACK;");
        return false;
    }

    for (const auto& s : sets) {
        const std::string ext_id = "set_" + std::to_string(s.id);
        sqlite3_reset(st_set.get());
        sqlite3_clear_bindings(st_set.get());
        sqlite3_bind_int(st_set.get(), 1, s.id);
        sqlite3_bind_text(st_set.get(), 2, ext_id.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st_set.get(), 3, s.name_en.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st_set.get(), 4, s.name_tr.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st_set.get(), 5, s.crate_tier.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(st_set.get(), 6, s.payout_value);
        sqlite3_bind_text(st_set.get(), 7, s.source_note.c_str(), -1, SQLITE_TRANSIENT);
        if (sqlite3_step(st_set.get()) != SQLITE_DONE) {
            SetErrorLocked(sqlite3_errmsg(db_));
            ExecLocked("ROLLBACK;");
            return false;
        }

        for (const auto& req : s.items) {
            sqlite3_reset(st_item.get());
            sqlite3_clear_bindings(st_item.get());
            sqlite3_bind_int(st_item.get(), 1, s.id);
            sqlite3_bind_text(st_item.get(), 2, req.item_slug.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(st_item.get(), 3, req.item_name.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_int(st_item.get(), 4, std::max(1, req.required_qty));
            sqlite3_bind_int(st_item.get(), 5, std::max(0, req.owned_qty));
            sqlite3_bind_text(st_item.get(), 6, req.icon_slug.c_str(), -1, SQLITE_TRANSIENT);
            if (sqlite3_step(st_item.get()) != SQLITE_DONE) {
                SetErrorLocked(sqlite3_errmsg(db_));
                ExecLocked("ROLLBACK;");
                return false;
            }
        }
    }

    return ExecLocked("COMMIT;");
}

bool Database::UpdateCollectionProgress(int set_id, const std::string& item_slug, int owned_qty) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return false;
    ScopedStmt st(db_, R"SQL(
        UPDATE collection_items
        SET owned_qty = MAX(0, MIN(?, required_qty))
        WHERE set_id = ? AND item_slug = ?;
    )SQL");
    if (!st) return false;
    sqlite3_bind_int(st.get(), 1, std::max(0, owned_qty));
    sqlite3_bind_int(st.get(), 2, set_id);
    sqlite3_bind_text(st.get(), 3, item_slug.c_str(), -1, SQLITE_TRANSIENT);
    return sqlite3_step(st.get()) == SQLITE_DONE;
}

std::unordered_map<std::string, std::string> Database::GetNeededCollectionItems(
    const std::string& lang) const {
    std::unordered_map<std::string, std::string> needed;
    const auto sets = GetAllCollections();
    for (const auto& s : sets) {
        if (s.IsComplete()) continue;
        for (const auto& item : s.items) {
            if (!item.IsSatisfied() && needed.find(item.item_slug) == needed.end()) {
                needed.emplace(item.item_slug,
                               s.DisplayName(lang) + " (" + std::to_string(item.RemainingQty()) + " left)");
            }
        }
    }
    return needed;
}

int Database::GetCollectionCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return 0;
    ScopedStmt st(db_, "SELECT COUNT(*) FROM collection_sets;");
    return (st && sqlite3_step(st.get()) == SQLITE_ROW) ? sqlite3_column_int(st.get(), 0) : 0;
}

// ============================================================
// Map Markers
// ============================================================

std::vector<MapMarker> Database::GetMapMarkers(const std::string& map_id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<MapMarker> out;
    if (!db_) return out;

    const char* sql = map_id.empty()
        ? "SELECT id, map_id, category, label_en, label_tr, x_norm, y_norm, linked_slug, notes, user_created FROM map_markers ORDER BY id ASC;"
        : "SELECT id, map_id, category, label_en, label_tr, x_norm, y_norm, linked_slug, notes, user_created FROM map_markers WHERE map_id = ? ORDER BY id ASC;";

    ScopedStmt st(db_, sql);
    if (!st) return out;
    if (!map_id.empty()) {
        sqlite3_bind_text(st.get(), 1, map_id.c_str(), -1, SQLITE_TRANSIENT);
    }

    while (sqlite3_step(st.get()) == SQLITE_ROW) {
        MapMarker m;
        m.id = sqlite3_column_int(st.get(), 0);
        m.map_id = ColText(st.get(), 1);
        m.category = ColText(st.get(), 2);
        m.label_en = ColText(st.get(), 3);
        m.label_tr = ColText(st.get(), 4);
        m.x_norm = sqlite3_column_double(st.get(), 5);
        m.y_norm = sqlite3_column_double(st.get(), 6);
        m.linked_slug = ColText(st.get(), 7);
        m.notes = ColText(st.get(), 8);
        m.user_created = sqlite3_column_int(st.get(), 9) != 0;
        out.push_back(std::move(m));
    }
    return out;
}

int Database::AddMapMarker(const MapMarker& marker) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return -1;
    ScopedStmt st(db_, R"SQL(
        INSERT INTO map_markers (map_id, category, label_en, label_tr, x_norm, y_norm, linked_slug, notes, user_created)
        VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?);
    )SQL");
    if (!st) return -1;
    sqlite3_bind_text(st.get(), 1, marker.map_id.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st.get(), 2, marker.category.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st.get(), 3, marker.label_en.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st.get(), 4, marker.label_tr.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_double(st.get(), 5, marker.x_norm);
    sqlite3_bind_double(st.get(), 6, marker.y_norm);
    sqlite3_bind_text(st.get(), 7, marker.linked_slug.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st.get(), 8, marker.notes.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(st.get(), 9, marker.user_created ? 1 : 0);
    if (sqlite3_step(st.get()) != SQLITE_DONE) {
        SetErrorLocked(sqlite3_errmsg(db_));
        return -1;
    }
    return static_cast<int>(sqlite3_last_insert_rowid(db_));
}

bool Database::UpdateMapMarker(const MapMarker& marker) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return false;
    ScopedStmt st(db_, R"SQL(
        UPDATE map_markers
        SET map_id = ?, category = ?, label_en = ?, label_tr = ?, x_norm = ?, y_norm = ?, linked_slug = ?, notes = ?
        WHERE id = ?;
    )SQL");
    if (!st) return false;
    sqlite3_bind_text(st.get(), 1, marker.map_id.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st.get(), 2, marker.category.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st.get(), 3, marker.label_en.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st.get(), 4, marker.label_tr.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_double(st.get(), 5, marker.x_norm);
    sqlite3_bind_double(st.get(), 6, marker.y_norm);
    sqlite3_bind_text(st.get(), 7, marker.linked_slug.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st.get(), 8, marker.notes.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(st.get(), 9, marker.id);
    return sqlite3_step(st.get()) == SQLITE_DONE;
}

bool Database::DeleteMapMarker(int marker_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return false;
    ScopedStmt st(db_, "DELETE FROM map_markers WHERE id = ?;");
    if (!st) return false;
    sqlite3_bind_int(st.get(), 1, marker_id);
    return sqlite3_step(st.get()) == SQLITE_DONE;
}

// ============================================================
// Timers
// ============================================================

std::vector<TimerEntry> Database::GetAllTimers() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<TimerEntry> out;
    if (!db_) return out;
    ScopedStmt st(db_, R"SQL(
        SELECT id, label, category, duration_sec, remaining_sec, upgrade_level,
               active, auto_triggered, sound_enabled
        FROM timers ORDER BY id ASC;
    )SQL");
    if (!st) return out;
    while (sqlite3_step(st.get()) == SQLITE_ROW) {
        TimerEntry t;
        t.id = sqlite3_column_int(st.get(), 0);
        t.label = ColText(st.get(), 1);
        t.category = ColText(st.get(), 2);
        t.duration_sec = sqlite3_column_int(st.get(), 3);
        t.remaining_sec = sqlite3_column_int(st.get(), 4);
        t.upgrade_level = sqlite3_column_int(st.get(), 5);
        t.active = sqlite3_column_int(st.get(), 6) != 0;
        t.auto_triggered = sqlite3_column_int(st.get(), 7) != 0;
        t.sound_enabled = sqlite3_column_int(st.get(), 8) != 0;
        out.push_back(std::move(t));
    }
    return out;
}

int Database::UpsertTimer(const TimerEntry& timer) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return -1;
    if (timer.id > 0) {
        ScopedStmt st(db_, R"SQL(
            UPDATE timers
            SET label = ?, category = ?, duration_sec = ?, remaining_sec = ?,
                upgrade_level = ?, active = ?, auto_triggered = ?, sound_enabled = ?
            WHERE id = ?;
        )SQL");
        if (!st) return -1;
        sqlite3_bind_text(st.get(), 1, timer.label.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st.get(), 2, timer.category.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(st.get(), 3, timer.duration_sec);
        sqlite3_bind_int(st.get(), 4, timer.remaining_sec);
        sqlite3_bind_int(st.get(), 5, timer.upgrade_level);
        sqlite3_bind_int(st.get(), 6, timer.active ? 1 : 0);
        sqlite3_bind_int(st.get(), 7, timer.auto_triggered ? 1 : 0);
        sqlite3_bind_int(st.get(), 8, timer.sound_enabled ? 1 : 0);
        sqlite3_bind_int(st.get(), 9, timer.id);
        return (sqlite3_step(st.get()) == SQLITE_DONE) ? timer.id : -1;
    }

    ScopedStmt st(db_, R"SQL(
        INSERT INTO timers (label, category, duration_sec, remaining_sec, upgrade_level, active, auto_triggered, sound_enabled)
        VALUES (?, ?, ?, ?, ?, ?, ?, ?);
    )SQL");
    if (!st) return -1;
    sqlite3_bind_text(st.get(), 1, timer.label.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st.get(), 2, timer.category.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(st.get(), 3, timer.duration_sec);
    sqlite3_bind_int(st.get(), 4, timer.remaining_sec);
    sqlite3_bind_int(st.get(), 5, timer.upgrade_level);
    sqlite3_bind_int(st.get(), 6, timer.active ? 1 : 0);
    sqlite3_bind_int(st.get(), 7, timer.auto_triggered ? 1 : 0);
    sqlite3_bind_int(st.get(), 8, timer.sound_enabled ? 1 : 0);
    if (sqlite3_step(st.get()) != SQLITE_DONE) return -1;
    return static_cast<int>(sqlite3_last_insert_rowid(db_));
}

bool Database::DeleteTimer(int timer_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return false;
    ScopedStmt st(db_, "DELETE FROM timers WHERE id = ?;");
    if (!st) return false;
    sqlite3_bind_int(st.get(), 1, timer_id);
    return sqlite3_step(st.get()) == SQLITE_DONE;
}

// ============================================================
// Runs
// ============================================================

std::vector<RunRecord> Database::GetAllRuns(int limit) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<RunRecord> out;
    if (!db_) return out;
    ScopedStmt st(db_, R"SQL(
        SELECT id, started_at, ended_at, duration_sec, outcome, ko_count, death_count,
               jail_sec, avg_ping, server_region, estimated_loot_value, clip_path, notes
        FROM runs ORDER BY id DESC LIMIT ?;
    )SQL");
    if (!st) return out;
    sqlite3_bind_int(st.get(), 1, std::max(1, limit));
    while (sqlite3_step(st.get()) == SQLITE_ROW) {
        RunRecord r;
        r.id = sqlite3_column_int(st.get(), 0);
        r.started_at = ColText(st.get(), 1);
        r.ended_at = ColText(st.get(), 2);
        r.duration_sec = sqlite3_column_int(st.get(), 3);
        r.outcome = ColText(st.get(), 4);
        r.ko_count = sqlite3_column_int(st.get(), 5);
        r.death_count = sqlite3_column_int(st.get(), 6);
        r.jail_sec = sqlite3_column_int(st.get(), 7);
        r.avg_ping = sqlite3_column_int(st.get(), 8);
        r.server_region = ColText(st.get(), 9);
        r.estimated_loot_value = sqlite3_column_int(st.get(), 10);
        r.clip_path = ColText(st.get(), 11);
        r.notes = ColText(st.get(), 12);
        out.push_back(std::move(r));
    }
    return out;
}

int Database::InsertRun(const RunRecord& run) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return -1;
    ScopedStmt st(db_, R"SQL(
        INSERT INTO runs (
            started_at, ended_at, duration_sec, outcome, ko_count, death_count,
            jail_sec, avg_ping, server_region, estimated_loot_value, clip_path, notes
        ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?);
    )SQL");
    if (!st) return -1;
    sqlite3_bind_text(st.get(), 1, run.started_at.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st.get(), 2, run.ended_at.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(st.get(), 3, run.duration_sec);
    sqlite3_bind_text(st.get(), 4, run.outcome.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(st.get(), 5, run.ko_count);
    sqlite3_bind_int(st.get(), 6, run.death_count);
    sqlite3_bind_int(st.get(), 7, run.jail_sec);
    sqlite3_bind_int(st.get(), 8, run.avg_ping);
    sqlite3_bind_text(st.get(), 9, run.server_region.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(st.get(), 10, run.estimated_loot_value);
    sqlite3_bind_text(st.get(), 11, run.clip_path.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st.get(), 12, run.notes.c_str(), -1, SQLITE_TRANSIENT);
    if (sqlite3_step(st.get()) != SQLITE_DONE) return -1;
    return static_cast<int>(sqlite3_last_insert_rowid(db_));
}

bool Database::UpdateRun(const RunRecord& run) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return false;
    ScopedStmt st(db_, R"SQL(
        UPDATE runs
        SET started_at = ?, ended_at = ?, duration_sec = ?, outcome = ?, ko_count = ?,
            death_count = ?, jail_sec = ?, avg_ping = ?, server_region = ?,
            estimated_loot_value = ?, clip_path = ?, notes = ?
        WHERE id = ?;
    )SQL");
    if (!st) return false;
    sqlite3_bind_text(st.get(), 1, run.started_at.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st.get(), 2, run.ended_at.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(st.get(), 3, run.duration_sec);
    sqlite3_bind_text(st.get(), 4, run.outcome.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(st.get(), 5, run.ko_count);
    sqlite3_bind_int(st.get(), 6, run.death_count);
    sqlite3_bind_int(st.get(), 7, run.jail_sec);
    sqlite3_bind_int(st.get(), 8, run.avg_ping);
    sqlite3_bind_text(st.get(), 9, run.server_region.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(st.get(), 10, run.estimated_loot_value);
    sqlite3_bind_text(st.get(), 11, run.clip_path.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st.get(), 12, run.notes.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(st.get(), 13, run.id);
    return sqlite3_step(st.get()) == SQLITE_DONE;
}

bool Database::DeleteRun(int run_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return false;
    ScopedStmt st(db_, "DELETE FROM runs WHERE id = ?;");
    if (!st) return false;
    sqlite3_bind_int(st.get(), 1, run_id);
    return sqlite3_step(st.get()) == SQLITE_DONE;
}

// ============================================================
// Clips
// ============================================================

std::vector<ClipRecord> Database::GetAllClips(int limit) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<ClipRecord> out;
    if (!db_) return out;
    ScopedStmt st(db_, R"SQL(
        SELECT id, run_id, created_at, file_path, duration_sec, trigger_reason, notes
        FROM clips ORDER BY id DESC LIMIT ?;
    )SQL");
    if (!st) return out;
    sqlite3_bind_int(st.get(), 1, std::max(1, limit));
    while (sqlite3_step(st.get()) == SQLITE_ROW) {
        ClipRecord c;
        c.id = sqlite3_column_int(st.get(), 0);
        c.run_id = sqlite3_column_int(st.get(), 1);
        c.created_at = ColText(st.get(), 2);
        c.file_path = ColText(st.get(), 3);
        c.duration_sec = sqlite3_column_int(st.get(), 4);
        c.trigger_reason = ColText(st.get(), 5);
        c.notes = ColText(st.get(), 6);
        out.push_back(std::move(c));
    }
    return out;
}

int Database::InsertClip(const ClipRecord& clip) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return -1;
    ScopedStmt st(db_, R"SQL(
        INSERT INTO clips (run_id, created_at, file_path, duration_sec, trigger_reason, notes)
        VALUES (?, ?, ?, ?, ?, ?);
    )SQL");
    if (!st) return -1;
    sqlite3_bind_int(st.get(), 1, clip.run_id);
    sqlite3_bind_text(st.get(), 2, clip.created_at.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st.get(), 3, clip.file_path.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(st.get(), 4, clip.duration_sec);
    sqlite3_bind_text(st.get(), 5, clip.trigger_reason.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st.get(), 6, clip.notes.c_str(), -1, SQLITE_TRANSIENT);
    if (sqlite3_step(st.get()) != SQLITE_DONE) return -1;
    return static_cast<int>(sqlite3_last_insert_rowid(db_));
}

bool Database::DeleteClip(int clip_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return false;
    ScopedStmt st(db_, "DELETE FROM clips WHERE id = ?;");
    if (!st) return false;
    sqlite3_bind_int(st.get(), 1, clip_id);
    return sqlite3_step(st.get()) == SQLITE_DONE;
}

// ============================================================
// Settings & Metadata
// ============================================================

std::string Database::GetSetting(const std::string& key, const std::string& default_value) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return default_value;
    ScopedStmt st(db_, "SELECT value FROM settings WHERE key = ? LIMIT 1;");
    if (!st) return default_value;
    sqlite3_bind_text(st.get(), 1, key.c_str(), -1, SQLITE_TRANSIENT);
    if (sqlite3_step(st.get()) == SQLITE_ROW) {
        return ColText(st.get(), 0);
    }
    return default_value;
}

bool Database::SetSetting(const std::string& key, const std::string& value) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return false;
    ScopedStmt st(db_, "INSERT OR REPLACE INTO settings (key, value) VALUES (?, ?);");
    if (!st) return false;
    sqlite3_bind_text(st.get(), 1, key.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st.get(), 2, value.c_str(), -1, SQLITE_TRANSIENT);
    return sqlite3_step(st.get()) == SQLITE_DONE;
}

AppSettings Database::LoadSettings() const {
    AppSettings s;
    s.language = GetSetting("language", "en");
    s.overlay_visible = ParseBoolOr(GetSetting("overlay_visible", "1"), true);
    s.overlay_opacity = std::clamp(ParseFloatOr(GetSetting("overlay_opacity", "0.90"), 0.90f), 0.2f, 1.0f);
    s.reduce_motion = ParseBoolOr(GetSetting("reduce_motion", "0"), false);
    s.scan_mode_auto = ParseBoolOr(GetSetting("scan_mode_auto", "0"), false);
    s.scan_interval_ms = std::clamp(ParseIntOr(GetSetting("scan_interval_ms", "850"), 850), 250, 5000);
    s.show_minimap = ParseBoolOr(GetSetting("show_minimap", "1"), true);
    s.minimap_size = std::clamp(ParseFloatOr(GetSetting("minimap_size", "200.0"), 200.0f), 120.0f, 400.0f);
    s.popout_map_window = ParseBoolOr(GetSetting("popout_map_window", "0"), false);
    s.ffmpeg_enabled = ParseBoolOr(GetSetting("ffmpeg_enabled", "0"), false);
    s.ffmpeg_buffer_sec = std::clamp(ParseIntOr(GetSetting("ffmpeg_buffer_sec", "30"), 30), 10, 300);
    s.sound_alerts_enabled = ParseBoolOr(GetSetting("sound_alerts_enabled", "1"), true);
    s.sound_volume = std::clamp(ParseFloatOr(GetSetting("sound_volume", "0.60"), 0.60f), 0.0f, 1.0f);
    s.hotkey_scan = GetSetting("hotkey_scan", "Alt+F");
    s.hotkey_overlay = GetSetting("hotkey_overlay", "Alt+G");
    s.hotkey_map = GetSetting("hotkey_map", "Alt+M");
    s.hotkey_clip = GetSetting("hotkey_clip", "F9");
    s.custom_log_path = GetSetting("custom_log_path", "");
    s.hotkey_menu = GetSetting("hotkey_menu", "Insert");
    s.show_pinned_heist_hud = ParseBoolOr(GetSetting("show_pinned_heist_hud", "1"), true);
    s.show_status_pill = ParseBoolOr(GetSetting("show_status_pill", "1"), true);
    return s;
}

bool Database::SaveSettings(const AppSettings& s) {
    bool ok = true;
    ok &= SetSetting("language", s.language);
    ok &= SetSetting("overlay_visible", s.overlay_visible ? "1" : "0");
    ok &= SetSetting("overlay_opacity", std::to_string(s.overlay_opacity));
    ok &= SetSetting("reduce_motion", s.reduce_motion ? "1" : "0");
    ok &= SetSetting("scan_mode_auto", s.scan_mode_auto ? "1" : "0");
    ok &= SetSetting("scan_interval_ms", std::to_string(s.scan_interval_ms));
    ok &= SetSetting("show_minimap", s.show_minimap ? "1" : "0");
    ok &= SetSetting("minimap_size", std::to_string(s.minimap_size));
    ok &= SetSetting("popout_map_window", s.popout_map_window ? "1" : "0");
    ok &= SetSetting("ffmpeg_enabled", s.ffmpeg_enabled ? "1" : "0");
    ok &= SetSetting("ffmpeg_buffer_sec", std::to_string(s.ffmpeg_buffer_sec));
    ok &= SetSetting("sound_alerts_enabled", s.sound_alerts_enabled ? "1" : "0");
    ok &= SetSetting("sound_volume", std::to_string(s.sound_volume));
    ok &= SetSetting("hotkey_scan", s.hotkey_scan);
    ok &= SetSetting("hotkey_overlay", s.hotkey_overlay);
    ok &= SetSetting("hotkey_map", s.hotkey_map);
    ok &= SetSetting("hotkey_clip", s.hotkey_clip);
    ok &= SetSetting("custom_log_path", s.custom_log_path);
    ok &= SetSetting("hotkey_menu", s.hotkey_menu);
    ok &= SetSetting("show_pinned_heist_hud", s.show_pinned_heist_hud ? "1" : "0");
    ok &= SetSetting("show_status_pill", s.show_status_pill ? "1" : "0");
    return ok;
}

std::string Database::GetMeta(const std::string& key, const std::string& default_value) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return default_value;
    ScopedStmt st(db_, "SELECT value FROM meta WHERE key = ? LIMIT 1;");
    if (!st) return default_value;
    sqlite3_bind_text(st.get(), 1, key.c_str(), -1, SQLITE_TRANSIENT);
    if (sqlite3_step(st.get()) == SQLITE_ROW) {
        return ColText(st.get(), 0);
    }
    return default_value;
}

bool Database::SetMeta(const std::string& key, const std::string& value) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return false;
    ScopedStmt st(db_, "INSERT OR REPLACE INTO meta (key, value) VALUES (?, ?);");
    if (!st) return false;
    sqlite3_bind_text(st.get(), 1, key.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st.get(), 2, value.c_str(), -1, SQLITE_TRANSIENT);
    return sqlite3_step(st.get()) == SQLITE_DONE;
}

} // namespace rr
