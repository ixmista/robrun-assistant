#include "core/log_watcher.h"
#include "data/database.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <ctime>
#include <iomanip>
#include <sstream>
#include <vector>

namespace rr {

namespace {

std::string_view TrimView(std::string_view sv) {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n')) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n')) {
        sv.remove_suffix(1);
    }
    return sv;
}

bool ExtractQuotedValue(std::string_view line, std::string_view prefix, std::string& out) {
    const size_t pos = line.find(prefix);
    if (pos == std::string_view::npos) {
        return false;
    }
    const size_t q1 = line.find('"', pos + prefix.size());
    if (q1 == std::string_view::npos) {
        return false;
    }
    const size_t q2 = line.find('"', q1 + 1);
    if (q2 == std::string_view::npos) {
        return false;
    }
    out.assign(line.substr(q1 + 1, q2 - q1 - 1));
    return true;
}

bool ExtractKeyValueToken(std::string_view line, std::string_view key, std::string& out) {
    const size_t pos = line.find(key);
    if (pos == std::string_view::npos) {
        return false;
    }
    const size_t start = pos + key.size();
    size_t end = start;
    while (end < line.size() && line[end] != ' ' && line[end] != '\t' && line[end] != '\r' && line[end] != '\n') {
        ++end;
    }
    if (end <= start) {
        return false;
    }
    out.assign(line.substr(start, end - start));
    return true;
}

bool ParseIntSafe(std::string_view sv, int& out) {
    if (sv.empty()) return false;
    int sign = 1;
    size_t i = 0;
    if (sv[0] == '-') {
        sign = -1;
        i = 1;
    }
    if (i >= sv.size()) return false;
    int val = 0;
    for (; i < sv.size(); ++i) {
        if (!std::isdigit(static_cast<unsigned char>(sv[i]))) {
            return false;
        }
        val = val * 10 + (sv[i] - '0');
    }
    out = val * sign;
    return true;
}

} // namespace

LogWatcher::LogWatcher() : log_path_(DefaultLogPath()) {}

LogWatcher::~LogWatcher() = default;

std::filesystem::path LogWatcher::DefaultLogPath() {
    wchar_t buf[MAX_PATH] = {};
    DWORD len = GetEnvironmentVariableW(L"USERPROFILE", buf, MAX_PATH);
    if (len > 0 && len < MAX_PATH) {
        return std::filesystem::path(buf) / L"AppData" / L"LocalLow" / L"Kefir" / L"ROB RUN" / L"Player.log";
    }
    return std::filesystem::path(L"Player.log");
}

void LogWatcher::SetLogPath(const std::filesystem::path& path) {
    std::lock_guard<std::mutex> lock(mutex_);
    log_path_ = path.empty() ? DefaultLogPath() : path;
    file_offset_ = 0;
    initialized_offset_ = false;
    partial_line_.clear();
}

std::filesystem::path LogWatcher::GetLogPath() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return log_path_;
}

void LogWatcher::AttachDatabase(Database* db) {
    std::lock_guard<std::mutex> lock(mutex_);
    db_ = db;
}

void LogWatcher::SetCallbacks(LogWatcherCallbacks callbacks) {
    std::lock_guard<std::mutex> lock(mutex_);
    callbacks_ = std::move(callbacks);
}

void LogWatcher::Reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    file_offset_ = 0;
    initialized_offset_ = false;
    partial_line_.clear();
    state_ = GameLiveState{};
    run_active_ = false;
    active_run_ = RunRecord{};
    last_completed_run_.reset();
    last_closed_run_id_ = 0;
    secs_since_last_run_close_ = 999.0;
    in_prison_ = false;
    expecting_prison_battle_ = false;
    run_elapsed_accum_ = 0.0;
    jail_elapsed_accum_ = 0.0;
    ping_sum_ = 0;
    ping_samples_ = 0;
}

std::string LogWatcher::CurrentIsoTimestamp() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t t = std::chrono::system_clock::to_time_t(now);
    std::tm tm_buf{};
    localtime_s(&tm_buf, &t);
    std::ostringstream oss;
    oss << std::put_time(&tm_buf, "%Y-%m-%dT%H:%M:%S");
    return oss.str();
}

std::string LogWatcher::ExtractRegionFromHost(std::string_view host) {
    // Examples:
    //   prod-game-eu-0-battle-g1-gcore-20.rob-run.kefir.games. -> "EU-0"
    //   prod-game-us-east-1-battle-... -> "US-EAST"
    //   prod-game-center-18.rob-run.kefir.games. -> "" (center/auth server, not regional)
    constexpr std::string_view kPrefix = "prod-game-";
    const size_t p = host.find(kPrefix);
    if (p == std::string_view::npos) {
        return {};
    }
    std::string_view rest = host.substr(p + kPrefix.size());
    if (rest.rfind("center", 0) == 0) {
        return {};
    }

    // Collect up to 2 hyphen tokens before "battle" or "region"
    std::vector<std::string> parts;
    size_t start = 0;
    while (start < rest.size() && parts.size() < 2) {
        size_t dash = rest.find('-', start);
        size_t dot = rest.find('.', start);
        size_t end = std::min(dash, dot);
        std::string_view tok = (end == std::string_view::npos) ? rest.substr(start) : rest.substr(start, end - start);
        if (tok.empty() || tok == "battle" || tok == "region" || tok == "user") {
            break;
        }
        std::string upper(tok);
        std::transform(upper.begin(), upper.end(), upper.begin(), [](unsigned char c) {
            return static_cast<char>(std::toupper(c));
        });
        parts.push_back(std::move(upper));
        if (end == std::string_view::npos || end == dot) {
            break;
        }
        start = end + 1;
    }

    if (parts.empty()) return {};
    if (parts.size() == 1) return parts[0];
    return parts[0] + "-" + parts[1];
}

void LogWatcher::Poll(double dt_sec, bool game_window_detected) {
    AdvanceClock(dt_sec);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (game_window_detected) {
            state_.game_running = true;
        }
    }
    ReadNewFileBytes();
}

void LogWatcher::ReadNewFileBytes() {
    std::filesystem::path path_copy;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        path_copy = log_path_;
    }

    // Strictly read-only, non-locking share flags so Unity can write/rotate freely
    HANDLE hFile = CreateFileW(
        path_copy.c_str(),
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);

    if (hFile == INVALID_HANDLE_VALUE) {
        return;
    }

    LARGE_INTEGER file_size_li{};
    if (!GetFileSizeEx(hFile, &file_size_li)) {
        CloseHandle(hFile);
        return;
    }
    const uint64_t file_size = static_cast<uint64_t>(std::max<LONGLONG>(0, file_size_li.QuadPart));

    uint64_t read_from = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!initialized_offset_) {
            // On first attach, parse recent tail (up to last 256 KB) to recover current live state
            constexpr uint64_t kInitialTailBytes = 256ULL * 1024ULL;
            file_offset_ = (file_size > kInitialTailBytes) ? (file_size - kInitialTailBytes) : 0;
            initialized_offset_ = true;
        } else if (file_size < file_offset_) {
            // Player.log was truncated/recreated on new ROB RUN launch
            file_offset_ = 0;
            partial_line_.clear();
            state_.game_running = true;
        }
        read_from = file_offset_;
    }

    if (file_size <= read_from) {
        CloseHandle(hFile);
        return;
    }

    LARGE_INTEGER seek_pos{};
    seek_pos.QuadPart = static_cast<LONGLONG>(read_from);
    if (!SetFilePointerEx(hFile, seek_pos, nullptr, FILE_BEGIN)) {
        CloseHandle(hFile);
        return;
    }

    constexpr DWORD kChunkSize = 65536;
    std::vector<char> buffer(kChunkSize);
    std::string chunk_accum;

    uint64_t total_read = 0;
    // Cap per-poll read to 512 KB so we never stall the UI frame
    constexpr uint64_t kMaxBytesPerPoll = 512ULL * 1024ULL;
    while (total_read < kMaxBytesPerPoll) {
        DWORD bytes_read = 0;
        if (!ReadFile(hFile, buffer.data(), kChunkSize, &bytes_read, nullptr) || bytes_read == 0) {
            break;
        }
        chunk_accum.append(buffer.data(), bytes_read);
        total_read += bytes_read;
    }
    CloseHandle(hFile);

    if (chunk_accum.empty()) {
        return;
    }

    std::vector<std::string> complete_lines;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        file_offset_ += total_read;
        partial_line_.append(chunk_accum);

        size_t line_start = 0;
        while (true) {
            const size_t nl = partial_line_.find('\n', line_start);
            if (nl == std::string::npos) {
                break;
            }
            complete_lines.emplace_back(partial_line_.substr(line_start, nl - line_start));
            line_start = nl + 1;
        }
        if (line_start > 0) {
            partial_line_.erase(0, line_start);
        }
    }

    for (const auto& line : complete_lines) {
        ProcessLine(line);
    }
}

void LogWatcher::AdvanceClock(double dt_sec) {
    if (dt_sec <= 0.0) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (run_active_) {
        run_elapsed_accum_ += dt_sec;
        state_.active_run_sec = static_cast<int>(run_elapsed_accum_);
        active_run_.duration_sec = state_.active_run_sec;
    }
    if (in_prison_) {
        jail_elapsed_accum_ += dt_sec;
        state_.active_jail_sec = static_cast<int>(jail_elapsed_accum_);
    }
    if (!run_active_ && secs_since_last_run_close_ < 600.0) {
        secs_since_last_run_close_ += dt_sec;
    }
}

bool LogWatcher::ProcessLine(std::string_view raw_line) {
    const std::string_view line = TrimView(raw_line);
    if (line.empty()) {
        return false;
    }

    // Callbacks invoked outside mutex_ so callbacks can safely query LogWatcher or DB
    std::function<void()> deferred_cb;
    bool handled = false;

    {
        std::lock_guard<std::mutex> lock(mutex_);

        // 1) NetworkStep transitions
        std::string step;
        if (ExtractQuotedValue(line, "NetworkStep - Changed on ", step)) {
            handled = true;
            state_.game_running = true;

            if (step == "WaitStartMainMenuInput") {
                if (run_active_) {
                    FinishActiveRunLocked(state_.life_state == PlayerLifeState::Dead ? "Dead" : "Extracted");
                    if (callbacks_.on_run_finished && last_completed_run_) {
                        auto rec = *last_completed_run_;
                        auto fn = callbacks_.on_run_finished;
                        deferred_cb = [fn, rec]() { fn(rec); };
                    }
                }
                if (in_prison_) {
                    ExitPrisonLocked();
                }
                expecting_prison_battle_ = false;
                state_.zone = NetworkZone::MainMenu;
                state_.last_event_text = "Main Menu";
            } else if (step == "InRealmNotInBattle") {
                if (run_active_) {
                    const std::string outcome = (state_.life_state == PlayerLifeState::Dead) ? "Dead" : "Extracted";
                    FinishActiveRunLocked(outcome);
                    if (callbacks_.on_run_finished && last_completed_run_) {
                        auto rec = *last_completed_run_;
                        auto fn = callbacks_.on_run_finished;
                        deferred_cb = [fn, rec]() { fn(rec); };
                    }
                }
                if (in_prison_) {
                    const int elapsed_jail = state_.active_jail_sec;
                    ExitPrisonLocked();
                    if (callbacks_.on_prison_exited) {
                        auto fn = callbacks_.on_prison_exited;
                        auto prev = deferred_cb;
                        deferred_cb = [prev, fn, elapsed_jail]() {
                            if (prev) prev();
                            fn(elapsed_jail);
                        };
                    }
                }
                expecting_prison_battle_ = false;
                state_.zone = NetworkZone::Realm;
                state_.last_event_text = "In Realm";
            } else if (step == "JoinSettlement") {
                if (in_prison_) {
                    const int elapsed_jail = state_.active_jail_sec;
                    ExitPrisonLocked();
                    if (callbacks_.on_prison_exited) {
                        auto fn = callbacks_.on_prison_exited;
                        deferred_cb = [fn, elapsed_jail]() { fn(elapsed_jail); };
                    }
                }
                expecting_prison_battle_ = false;
                state_.zone = NetworkZone::Settlement;
                state_.last_event_text = "Settlement";
            } else if (step == "JoinHub") {
                if (run_active_) {
                    FinishActiveRunLocked(state_.life_state == PlayerLifeState::Dead ? "Dead" : "Extracted");
                    if (callbacks_.on_run_finished && last_completed_run_) {
                        auto rec = *last_completed_run_;
                        auto fn = callbacks_.on_run_finished;
                        deferred_cb = [fn, rec]() { fn(rec); };
                    }
                }
                if (in_prison_) {
                    const int elapsed_jail = state_.active_jail_sec;
                    ExitPrisonLocked();
                    if (callbacks_.on_prison_exited) {
                        auto fn = callbacks_.on_prison_exited;
                        auto prev = deferred_cb;
                        deferred_cb = [prev, fn, elapsed_jail]() {
                            if (prev) prev();
                            fn(elapsed_jail);
                        };
                    }
                }
                expecting_prison_battle_ = false;
                state_.zone = NetworkZone::Hub;
                state_.last_event_text = "Hub";
            } else if (step == "InPrisonNotInBattle" || step == "SendingUserJoinPrisonBattleMessage") {
                expecting_prison_battle_ = true;
                const bool was_in_prison = in_prison_;
                EnterPrisonLocked();
                state_.zone = NetworkZone::Prison;
                state_.last_event_text = "Prison";
                if (!was_in_prison && callbacks_.on_prison_entered) {
                    auto fn = callbacks_.on_prison_entered;
                    deferred_cb = [fn]() { fn(240); }; // Default 4m prison sentence timer
                }
            } else if (step == "InBattle") {
                if (in_prison_ || expecting_prison_battle_) {
                    // Prison instance battle room — stay in Prison state
                    state_.zone = NetworkZone::Prison;
                    state_.last_event_text = "Prison Yard";
                } else {
                    state_.zone = NetworkZone::InBattle;
                    state_.last_event_text = "In Raid";
                    if (!run_active_) {
                        StartNewRunLocked();
                        if (callbacks_.on_run_started) {
                            auto rec = active_run_;
                            auto fn = callbacks_.on_run_started;
                            deferred_cb = [fn, rec]() { fn(rec); };
                        }
                    }
                }
            }
        }
        // 2) Battle disconnect
        else if (line.find("RoomConnection.DisconnectedNetworkPeerPacket battle") != std::string_view::npos) {
            handled = true;
            state_.last_event_text = "Battle Disconnected";
            if (run_active_) {
                std::string outcome = "Disconnected";
                if (state_.life_state == PlayerLifeState::Dead || state_.run_death_count > 0) {
                    outcome = "Dead";
                }
                FinishActiveRunLocked(outcome);
                if (callbacks_.on_run_finished && last_completed_run_) {
                    auto rec = *last_completed_run_;
                    auto fn = callbacks_.on_run_finished;
                    deferred_cb = [fn, rec]() { fn(rec); };
                }
            }
        }
        // 3) Role init (prisoner confirmation)
        else if (line.find("Init role: prisoner") != std::string_view::npos) {
            handled = true;
            const bool was_in_prison = in_prison_;
            EnterPrisonLocked();
            state_.zone = NetworkZone::Prison;
            state_.last_event_text = "Role: Prisoner";
            if (!was_in_prison && callbacks_.on_prison_entered) {
                auto fn = callbacks_.on_prison_entered;
                deferred_cb = [fn]() { fn(240); };
            }
        }
        // 4) Host / Region extraction
        else if (line.find("ConnectUpdater.GetAddress") != std::string_view::npos &&
                 line.find("host=") != std::string_view::npos) {
            std::string host;
            if (ExtractKeyValueToken(line, "host=", host)) {
                const std::string region = ExtractRegionFromHost(host);
                if (!region.empty()) {
                    handled = true;
                    state_.region = region;
                    if (run_active_) {
                        active_run_.server_region = region;
                    }
                }
            }
        }
        // 5) Ping extraction
        else if (line.find("ConnectUpdater.GetPing completed") != std::string_view::npos &&
                 line.find("ping=") != std::string_view::npos) {
            std::string ping_str;
            int ping_val = 0;
            if (ExtractKeyValueToken(line, "ping=", ping_str) && ParseIntSafe(ping_str, ping_val) && ping_val >= 0) {
                handled = true;
                const bool is_battle = (line.find("id=battle") != std::string_view::npos);
                RecordPingLocked(ping_val, is_battle);
            }
        }
        // 6) Player life/movement state transitions: "[Info] Change state: Idle -> KnockedOut"
        else if (line.find("Change state:") != std::string_view::npos) {
            const size_t arrow = line.find("->");
            if (arrow != std::string_view::npos) {
                std::string_view target = TrimView(line.substr(arrow + 2));
                handled = true;
                state_.game_running = true;
                if (target == "KnockedOut") {
                    state_.life_state = PlayerLifeState::KnockedOut;
                    state_.run_ko_count += 1;
                    if (run_active_) {
                        active_run_.ko_count = state_.run_ko_count;
                    }
                    state_.last_event_text = "Knocked Out";
                } else if (target == "Dead") {
                    state_.life_state = PlayerLifeState::Dead;
                    state_.run_death_count += 1;
                    if (run_active_) {
                        active_run_.death_count = state_.run_death_count;
                    }
                    state_.last_event_text = "Dead";
                } else if (target == "Idle") {
                    state_.life_state = PlayerLifeState::Idle;
                } else if (target == "InVehicle") {
                    state_.life_state = PlayerLifeState::InVehicle;
                } else if (target == "Swimming") {
                    state_.life_state = PlayerLifeState::Swimming;
                }
            }
        }
        // 7) Party state
        else if (line.find("Has party changed:") != std::string_view::npos) {
            handled = true;
            state_.has_party = (line.find("True") != std::string_view::npos ||
                                line.find("true") != std::string_view::npos);
            state_.last_event_text = state_.has_party ? "Party Joined" : "Solo";
        }
        // 8) Game Quit
        else if (line.find("Game.Quit") != std::string_view::npos) {
            handled = true;
            if (run_active_) {
                FinishActiveRunLocked("Disconnected");
                if (callbacks_.on_run_finished && last_completed_run_) {
                    auto rec = *last_completed_run_;
                    auto fn = callbacks_.on_run_finished;
                    deferred_cb = [fn, rec]() { fn(rec); };
                }
            }
            if (in_prison_) {
                ExitPrisonLocked();
            }
            state_.game_running = false;
            state_.zone = NetworkZone::Unknown;
            state_.life_state = PlayerLifeState::Idle;
            state_.last_event_text = "Game Quit";
        }
    }

    if (deferred_cb) {
        deferred_cb();
    }
    return handled;
}

void LogWatcher::StartNewRunLocked() {
    run_active_ = true;
    run_elapsed_accum_ = 0.0;
    state_.active_run_sec = 0;
    state_.run_ko_count = 0;
    state_.run_death_count = 0;
    ping_sum_ = 0;
    ping_samples_ = 0;

    active_run_ = RunRecord{};
    active_run_.started_at = CurrentIsoTimestamp();
    active_run_.outcome = "InProgress";
    active_run_.server_region = state_.region;
    active_run_.avg_ping = state_.ping_ms;

    if (state_.ping_ms > 0) {
        ping_sum_ = state_.ping_ms;
        ping_samples_ = 1;
    }

    if (db_ && db_->IsOpen()) {
        active_run_.id = db_->InsertRun(active_run_);
    }
}

void LogWatcher::FinishActiveRunLocked(const std::string& outcome) {
    if (!run_active_) {
        return;
    }

    active_run_.ended_at = CurrentIsoTimestamp();
    active_run_.duration_sec = static_cast<int>(run_elapsed_accum_);
    active_run_.outcome = outcome;
    active_run_.ko_count = state_.run_ko_count;
    active_run_.death_count = state_.run_death_count;
    if (ping_samples_ > 0) {
        active_run_.avg_ping = static_cast<int>(ping_sum_ / ping_samples_);
    } else {
        active_run_.avg_ping = state_.ping_ms;
    }
    if (active_run_.server_region.empty()) {
        active_run_.server_region = state_.region;
    }

    if (db_ && db_->IsOpen()) {
        if (active_run_.id > 0) {
            db_->UpdateRun(active_run_);
        } else {
            active_run_.id = db_->InsertRun(active_run_);
        }
    }

    last_completed_run_ = active_run_;
    last_closed_run_id_ = active_run_.id;
    secs_since_last_run_close_ = 0.0;

    run_active_ = false;
    run_elapsed_accum_ = 0.0;
    state_.active_run_sec = 0;
}

void LogWatcher::EnterPrisonLocked() {
    if (run_active_) {
        FinishActiveRunLocked("Arrested");
    } else if (last_completed_run_ && secs_since_last_run_close_ <= 15.0 &&
               last_completed_run_->outcome == "Disconnected") {
        // Player disconnected from battle directly into prison
        last_completed_run_->outcome = "Arrested";
        if (db_ && db_->IsOpen() && last_completed_run_->id > 0) {
            db_->UpdateRun(*last_completed_run_);
        }
    }

    if (!in_prison_) {
        in_prison_ = true;
        jail_elapsed_accum_ = 0.0;
        state_.active_jail_sec = 0;
    }
}

void LogWatcher::ExitPrisonLocked() {
    if (!in_prison_) {
        return;
    }
    const int jail_duration = static_cast<int>(jail_elapsed_accum_);
    if (last_completed_run_ && last_completed_run_->outcome == "Arrested") {
        last_completed_run_->jail_sec += jail_duration;
        if (db_ && db_->IsOpen() && last_completed_run_->id > 0) {
            db_->UpdateRun(*last_completed_run_);
        }
    }
    in_prison_ = false;
    expecting_prison_battle_ = false;
    jail_elapsed_accum_ = 0.0;
    state_.active_jail_sec = 0;
}

void LogWatcher::RecordPingLocked(int ping_ms, bool is_battle) {
    state_.ping_ms = ping_ms;
    if (run_active_ && (is_battle || ping_samples_ == 0)) {
        ping_sum_ += ping_ms;
        ping_samples_ += 1;
        active_run_.avg_ping = static_cast<int>(ping_sum_ / ping_samples_);
    }
}

GameLiveState LogWatcher::GetLiveState() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return state_;
}

std::optional<RunRecord> LogWatcher::GetActiveRun() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!run_active_) {
        return std::nullopt;
    }
    return active_run_;
}

std::optional<RunRecord> LogWatcher::GetLastCompletedRun() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return last_completed_run_;
}

int LogWatcher::GetActiveRunDbId() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return run_active_ ? active_run_.id : last_closed_run_id_;
}

} // namespace rr
