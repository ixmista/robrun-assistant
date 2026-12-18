#pragma once

#include "data/database.h"
#include "data/models.h"

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace rr {

struct SyncResult {
    bool ok = false;
    int items_synced = 0;
    int heists_synced = 0;
    int weapons_synced = 0;
    int shipments_synced = 0;
    std::string status_message;
    std::string timestamp_iso;
    std::string attribution = "Data powered by metaforge.app";
};

struct UpdateCheckResult {
    bool ok = false;
    bool update_available = false;
    std::string latest_version;
    std::string download_url;
    std::string changelog;
    std::string error_message;
};

class ApiSync {
public:
    static constexpr const char* kUserAgent =
        "RobRunAssistant/1.0 (+https://github.com/robrun-assistant)";
    static constexpr const char* kAttribution =
        "Data powered by metaforge.app";
    static constexpr const char* kMetaForgeBaseUrl =
        "https://metaforge.app/api/rob-run";

    ApiSync() = default;
    ~ApiSync();

    ApiSync(const ApiSync&) = delete;
    ApiSync& operator=(const ApiSync&) = delete;

    // Synchronous fetch from MetaForge public JSON endpoints (items, heists, weapons, shipments)
    // and upsert into SQLite. Respects rate limits with polite pacing.
    SyncResult SyncFromMetaForge(Database& db);

    // Asynchronous sync wrapper (does not block UI render thread)
    bool StartSyncAsync(Database& db, std::function<void(const SyncResult&)> callback = nullptr);
    bool IsSyncing() const;
    SyncResult GetLastResult() const;

    // Checks optional GitHub JSON manifest for newer data/app release
    UpdateCheckResult CheckGitHubManifest(const std::string& manifest_url,
                                          const std::string& current_version) const;

    // Low-level WinHTTP GET helper (UTF-8 response body)
    static bool HttpGet(const std::string& url,
                        std::string& out_body,
                        std::string& out_error,
                        int timeout_ms = 15000);

private:
    std::atomic<bool> syncing_{false};
    mutable std::mutex result_mutex_;
    SyncResult last_result_;
    std::thread worker_thread_;
};

} // namespace rr
