#pragma once

#include "data/models.h"

#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct sqlite3;

namespace rr {

class Database {
public:
    Database() = default;
    ~Database();

    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;

    // Opens or creates user companion DB at db_path.
    // If seed_path exists, copies/migrates verified MetaForge seed data into db_path
    // while preserving user progress (collections, custom pins, timers, runs, clips, settings).
    bool Open(const std::filesystem::path& db_path,
              const std::filesystem::path& seed_path = {});
    void Close();
    bool IsOpen() const;
    std::string LastError() const;

    // Items
    std::vector<Item> GetAllItems() const;
    std::optional<Item> GetItemBySlug(const std::string& slug) const;
    std::vector<Item> SearchItems(const std::string& query,
                                  const std::string& category = {},
                                  const std::string& rarity = {}) const;
    std::vector<std::string> GetItemCategories() const;
    std::vector<std::string> GetItemRarities() const;
    bool UpsertItems(const std::vector<Item>& items);
    int GetItemCount() const;

    // Weapons
    std::vector<WeaponStats> GetAllWeapons() const;
    std::optional<WeaponStats> GetWeaponBySlug(const std::string& slug) const;
    bool UpsertWeapons(const std::vector<WeaponStats>& weapons);
    int GetWeaponCount() const;

    // Heists
    std::vector<Heist> GetAllHeists() const;
    std::optional<Heist> GetHeistBySlug(const std::string& slug) const;
    bool UpsertHeists(const std::vector<Heist>& heists);
    bool SetHeistPinned(const std::string& heist_slug, bool pinned);
    std::unordered_set<std::string> GetPinnedHeistSlugs() const;
    std::unordered_set<std::string> GetPinnedHeistRequirementSlugs() const;
    int GetHeistCount() const;

    // Collection Sets & User Progress
    std::vector<CollectionSet> GetAllCollections() const;
    bool UpsertCollections(const std::vector<CollectionSet>& sets);
    bool UpdateCollectionProgress(int set_id, const std::string& item_slug, int owned_qty);
    std::unordered_map<std::string, std::string> GetNeededCollectionItems(const std::string& lang = "en") const;
    int GetCollectionCount() const;

    // Map Markers
    std::vector<MapMarker> GetMapMarkers(const std::string& map_id = {}) const;
    int AddMapMarker(const MapMarker& marker);
    bool UpdateMapMarker(const MapMarker& marker);
    bool DeleteMapMarker(int marker_id);

    // Timers
    std::vector<TimerEntry> GetAllTimers() const;
    int UpsertTimer(const TimerEntry& timer);
    bool DeleteTimer(int timer_id);

    // Runs
    std::vector<RunRecord> GetAllRuns(int limit = 500) const;
    int InsertRun(const RunRecord& run);
    bool UpdateRun(const RunRecord& run);
    bool DeleteRun(int run_id);

    // Clips
    std::vector<ClipRecord> GetAllClips(int limit = 200) const;
    int InsertClip(const ClipRecord& clip);
    bool DeleteClip(int clip_id);

    // Settings & Metadata
    AppSettings LoadSettings() const;
    bool SaveSettings(const AppSettings& settings);
    std::string GetSetting(const std::string& key, const std::string& default_value = {}) const;
    bool SetSetting(const std::string& key, const std::string& value);
    std::string GetMeta(const std::string& key, const std::string& default_value = {}) const;
    bool SetMeta(const std::string& key, const std::string& value);

private:
    bool InitSchemaLocked();
    bool EnsureColumnLocked(const char* table, const char* col, const char* col_def);
    bool ImportSeedLocked(const std::filesystem::path& seed_path);
    bool ExecLocked(const char* sql);
    void SetErrorLocked(const std::string& msg) const;

    mutable std::mutex mutex_;
    sqlite3* db_ = nullptr;
    mutable std::string last_error_;
};

} // namespace rr
