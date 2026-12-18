#pragma once

#include "data/models.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

namespace rr {

class Database;

struct LogWatcherCallbacks {
    std::function<void(const RunRecord&)> on_run_started;
    std::function<void(const RunRecord&)> on_run_finished;
    std::function<void(int default_jail_sec)> on_prison_entered;
    std::function<void(int elapsed_jail_sec)> on_prison_exited;
    std::function<void(const std::string&)> on_notable_event;
};

class LogWatcher {
public:
    LogWatcher();
    ~LogWatcher();

    LogWatcher(const LogWatcher&) = delete;
    LogWatcher& operator=(const LogWatcher&) = delete;

    // Resolves default %USERPROFILE%\AppData\LocalLow\Kefir\ROB RUN\Player.log
    static std::filesystem::path DefaultLogPath();

    // Configure log path (empty string falls back to DefaultLogPath) and optional DB for automatic RunRecord persistence
    void SetLogPath(const std::filesystem::path& path);
    std::filesystem::path GetLogPath() const;
    void AttachDatabase(Database* db);
    void SetCallbacks(LogWatcherCallbacks callbacks);

    // Non-blocking poll of Player.log (read-only FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE).
    // Safe to call every frame or every 150-250ms. dt_sec advances active run / jail counters.
    void Poll(double dt_sec, bool game_window_detected = false);

    // Deterministic line processor & clock tick for unit tests and replay
    bool ProcessLine(std::string_view line);
    void AdvanceClock(double dt_sec);
    void Reset();

    // Thread-safe state snapshots
    GameLiveState GetLiveState() const;
    std::optional<RunRecord> GetActiveRun() const;
    std::optional<RunRecord> GetLastCompletedRun() const;
    int GetActiveRunDbId() const;

    // Helpers exposed for unit testing
    static std::string ExtractRegionFromHost(std::string_view host);
    static std::string CurrentIsoTimestamp();

private:
    void ReadNewFileBytes();
    void StartNewRunLocked();
    void FinishActiveRunLocked(const std::string& outcome);
    void EnterPrisonLocked();
    void ExitPrisonLocked();
    void RecordPingLocked(int ping_ms, bool is_battle);

    mutable std::mutex mutex_;
    std::filesystem::path log_path_;
    Database* db_ = nullptr;
    LogWatcherCallbacks callbacks_;

    uint64_t file_offset_ = 0;
    bool initialized_offset_ = false;
    std::string partial_line_;

    GameLiveState state_;
    bool run_active_ = false;
    RunRecord active_run_;
    std::optional<RunRecord> last_completed_run_;
    int last_closed_run_id_ = 0;
    double secs_since_last_run_close_ = 999.0;

    bool in_prison_ = false;
    bool expecting_prison_battle_ = false;
    double run_elapsed_accum_ = 0.0;
    double jail_elapsed_accum_ = 0.0;

    int64_t ping_sum_ = 0;
    int ping_samples_ = 0;
};

} // namespace rr
