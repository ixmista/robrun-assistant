#include "audio/sound_alert.h"
#include "core/log_watcher.h"
#include "core/window_host.h"
#include "recorder/clip_recorder.h"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace {

int g_passed = 0;
int g_failed = 0;

void Expect(bool cond, const char* expr, int line) {
    if (cond) {
        ++g_passed;
    } else {
        ++g_failed;
        std::cerr << "[FAIL] line " << line << ": " << expr << "\n";
    }
}

#define CHECK(expr) Expect((expr), #expr, __LINE__)

void TestRegionExtraction() {
    CHECK(rr::LogWatcher::ExtractRegionFromHost("prod-game-eu-0-battle-g1-gcore-20.rob-run.kefir.games.") == "EU-0");
    CHECK(rr::LogWatcher::ExtractRegionFromHost("prod-game-eu-0-region-user-g1-gcore-42.rob-run.kefir.games.") == "EU-0");
    CHECK(rr::LogWatcher::ExtractRegionFromHost("prod-game-us-east-battle-01.rob-run.kefir.games.") == "US-EAST");
    CHECK(rr::LogWatcher::ExtractRegionFromHost("prod-game-center-18.rob-run.kefir.games.").empty());
}

void TestExtractionRunLifecycle() {
    rr::LogWatcher watcher;
    int started_count = 0;
    int finished_count = 0;
    rr::RunRecord finished_run{};

    rr::LogWatcherCallbacks cbs;
    cbs.on_run_started = [&](const rr::RunRecord&) { ++started_count; };
    cbs.on_run_finished = [&](const rr::RunRecord& r) {
        ++finished_count;
        finished_run = r;
    };
    watcher.SetCallbacks(cbs);

    CHECK(watcher.ProcessLine(R"([Network] NetworkStep - Changed on "WaitStartMainMenuInput".)"));
    CHECK(watcher.GetLiveState().zone == rr::NetworkZone::MainMenu);
    CHECK(watcher.GetLiveState().game_running);

    CHECK(watcher.ProcessLine(R"([Network] ConnectUpdater.GetAddress completed id=region_user host=prod-game-eu-0-region-user-g1-gcore-42.rob-run.kefir.games.)"));
    CHECK(watcher.GetLiveState().region == "EU-0");

    CHECK(watcher.ProcessLine(R"([Network] NetworkStep - Changed on "InRealmNotInBattle".)"));
    CHECK(watcher.GetLiveState().zone == rr::NetworkZone::Realm);

    CHECK(watcher.ProcessLine(R"([Network] NetworkStep - Changed on "JoinSettlement".)"));
    CHECK(watcher.GetLiveState().zone == rr::NetworkZone::Settlement);

    CHECK(watcher.ProcessLine(R"([Info] Has party changed: True)"));
    CHECK(watcher.GetLiveState().has_party);

    // Enter battle
    CHECK(watcher.ProcessLine(R"([Network] NetworkStep - Changed on "InBattle".)"));
    CHECK(watcher.GetLiveState().zone == rr::NetworkZone::InBattle);
    CHECK(started_count == 1);
    CHECK(watcher.GetActiveRun().has_value());

    CHECK(watcher.ProcessLine(R"([Network] ConnectUpdater.GetAddress started id=battle host=prod-game-eu-0-battle-g1-gcore-20.rob-run.kefir.games.)"));
    CHECK(watcher.ProcessLine(R"([Network] ConnectUpdater.GetPing completed id=battle address=178.107.11.245 ping=40)"));
    CHECK(watcher.ProcessLine(R"([Network] ConnectUpdater.GetPing completed id=battle address=178.107.11.245 ping=50)"));
    CHECK(watcher.GetLiveState().ping_ms == 50);

    CHECK(watcher.ProcessLine(R"([Info] Change state: Idle -> InVehicle)"));
    CHECK(watcher.GetLiveState().life_state == rr::PlayerLifeState::InVehicle);
    CHECK(watcher.ProcessLine(R"([Info] Change state: InVehicle -> Swimming)"));
    CHECK(watcher.GetLiveState().life_state == rr::PlayerLifeState::Swimming);
    CHECK(watcher.ProcessLine(R"([Info] Change state: Swimming -> Idle)"));
    CHECK(watcher.GetLiveState().life_state == rr::PlayerLifeState::Idle);

    watcher.AdvanceClock(125.0);
    CHECK(watcher.GetLiveState().active_run_sec == 125);

    // Extract back to Realm
    CHECK(watcher.ProcessLine(R"([Network] NetworkStep - Changed on "InRealmNotInBattle".)"));
    CHECK(finished_count == 1);
    CHECK(!watcher.GetActiveRun().has_value());
    CHECK(finished_run.outcome == "Extracted");
    CHECK(finished_run.duration_sec == 125);
    CHECK(finished_run.avg_ping == 45);
    CHECK(finished_run.server_region == "EU-0");
    CHECK(finished_run.ko_count == 0);
    CHECK(finished_run.death_count == 0);
}

void TestDeathAndPrisonSequence() {
    rr::LogWatcher watcher;
    int prison_entered = 0;
    int prison_exited = 0;
    int exited_jail_sec = 0;

    rr::LogWatcherCallbacks cbs;
    cbs.on_prison_entered = [&](int /*default_sec*/) { ++prison_entered; };
    cbs.on_prison_exited = [&](int elapsed_sec) {
        ++prison_exited;
        exited_jail_sec = elapsed_sec;
    };
    watcher.SetCallbacks(cbs);

    // Run 1: KO -> Dead -> Disconnect
    watcher.ProcessLine(R"([Network] NetworkStep - Changed on "InBattle".)");
    watcher.AdvanceClock(60.0);
    watcher.ProcessLine(R"([Info] Change state: Idle -> KnockedOut)");
    CHECK(watcher.GetLiveState().life_state == rr::PlayerLifeState::KnockedOut);
    CHECK(watcher.GetLiveState().run_ko_count == 1);

    watcher.ProcessLine(R"([Info] Change state: KnockedOut -> Dead)");
    CHECK(watcher.GetLiveState().life_state == rr::PlayerLifeState::Dead);
    CHECK(watcher.GetLiveState().run_death_count == 1);

    watcher.ProcessLine(R"([Network] RoomConnection.DisconnectedNetworkPeerPacket battle)");
    CHECK(watcher.GetLastCompletedRun().has_value());
    CHECK(watcher.GetLastCompletedRun()->outcome == "Dead");
    CHECK(watcher.GetLastCompletedRun()->ko_count == 1);
    CHECK(watcher.GetLastCompletedRun()->death_count == 1);

    watcher.ProcessLine(R"([Info] Change state: Dead -> Idle)");
    CHECK(watcher.GetLiveState().life_state == rr::PlayerLifeState::Idle);

    // Run 2: Arrested into real ROB RUN prison sequence
    watcher.ProcessLine(R"([Network] NetworkStep - Changed on "InBattle".)");
    watcher.AdvanceClock(45.0);
    watcher.ProcessLine(R"([Network] RoomConnection.DisconnectedNetworkPeerPacket battle)");
    CHECK(watcher.GetLastCompletedRun()->outcome == "Disconnected");

    // Immediately transitions to prison (as seen in real ROB RUN Player.log)
    watcher.ProcessLine(R"([Network] NetworkStep - Changed on "InPrisonNotInBattle".)");
    CHECK(watcher.GetLiveState().zone == rr::NetworkZone::Prison);
    CHECK(prison_entered == 1);
    CHECK(watcher.GetLastCompletedRun()->outcome == "Arrested");

    watcher.ProcessLine(R"([Network] NetworkStep - Changed on "SendingUserJoinPrisonBattleMessage".)");
    watcher.ProcessLine(R"([Network] NetworkStep - Changed on "InBattle".)");
    watcher.ProcessLine(R"([Info] Init role: prisoner)");
    // Still in Prison (should NOT start a normal raid run!)
    CHECK(watcher.GetLiveState().zone == rr::NetworkZone::Prison);
    CHECK(!watcher.GetActiveRun().has_value());

    watcher.AdvanceClock(95.0);
    CHECK(watcher.GetLiveState().active_jail_sec == 95);

    // Leave prison to Hub
    watcher.ProcessLine(R"([Network] NetworkStep - Changed on "JoinHub".)");
    CHECK(watcher.GetLiveState().zone == rr::NetworkZone::Hub);
    CHECK(prison_exited == 1);
    CHECK(exited_jail_sec == 95);
    CHECK(watcher.GetLastCompletedRun()->jail_sec == 95);

    // Party leave & Game.Quit
    watcher.ProcessLine(R"([Info] Has party changed: False)");
    CHECK(!watcher.GetLiveState().has_party);
    watcher.ProcessLine(R"([Info] Game.Quit)");
    CHECK(!watcher.GetLiveState().game_running);
    CHECK(watcher.GetLiveState().zone == rr::NetworkZone::Unknown);
}

void TestFileTailingAndTruncation() {
    const auto temp_log = std::filesystem::temp_directory_path() / "robrun_test_player.log";
    {
        std::ofstream ofs(temp_log, std::ios::binary | std::ios::trunc);
        ofs << "[Network] NetworkStep - Changed on \"WaitStartMainMenuInput\".\n";
    }

    rr::LogWatcher watcher;
    watcher.SetLogPath(temp_log);
    watcher.Poll(0.1);
    CHECK(watcher.GetLiveState().zone == rr::NetworkZone::MainMenu);

    // Append new lines incrementally
    {
        std::ofstream ofs(temp_log, std::ios::binary | std::ios::app);
        ofs << "[Network] NetworkStep - Changed on \"InBattle\".\n";
        ofs << "[Network] ConnectUpdater.GetPing completed id=battle address=1.2.3.4 ping=37\n";
    }
    watcher.Poll(1.0);
    CHECK(watcher.GetLiveState().zone == rr::NetworkZone::InBattle);
    CHECK(watcher.GetLiveState().ping_ms == 37);

    // Simulate Unity truncating/recreating Player.log on restart
    {
        std::ofstream ofs(temp_log, std::ios::binary | std::ios::trunc);
        ofs << "[Network] NetworkStep - Changed on \"JoinHub\".\n";
    }
    watcher.Poll(0.2);
    CHECK(watcher.GetLiveState().zone == rr::NetworkZone::Hub);

    std::error_code ec;
    std::filesystem::remove(temp_log, ec);
}

void TestHotkeyParsingAndSubsystems() {
    uint32_t mods = 0, vk = 0;
    CHECK(rr::WindowHost::ParseHotkey("Insert", mods, vk));
    CHECK(mods == 0 && vk == 0x2D); // VK_INSERT

    CHECK(rr::WindowHost::ParseHotkey("INS", mods, vk));
    CHECK(mods == 0 && vk == 0x2D);

    CHECK(rr::WindowHost::ParseHotkey("Alt+F", mods, vk));
    CHECK(mods == 0x0001 && vk == 'F');

    CHECK(rr::WindowHost::ParseHotkey("Alt+G", mods, vk));
    CHECK(mods == 0x0001 && vk == 'G');

    CHECK(rr::WindowHost::ParseHotkey("Alt+M", mods, vk));
    CHECK(mods == 0x0001 && vk == 'M');

    CHECK(rr::WindowHost::ParseHotkey("F9", mods, vk));
    CHECK(mods == 0 && vk == 0x78); // VK_F9

    CHECK(!rr::WindowHost::ParseHotkey("", mods, vk));

    // SoundAlert headless synthesis check
    rr::SoundAlert sound;
    CHECK(sound.Init(false));
    auto chime = rr::SoundAlert::SynthesizeChime(rr::AlertSound::TimerComplete, 48000);
    CHECK(chime.size() > 10000);
    float peak = 0.0f;
    for (float s : chime) {
        peak = std::max(peak, std::fabs(s));
    }
    CHECK(peak > 0.1f && peak <= 0.95f);

    // ClipRecorder must be OFF by default with zero processes
    rr::ClipRecorder recorder;
    CHECK(!recorder.IsEnabled());
    CHECK(!recorder.IsRecording());
    CHECK(recorder.SaveClip("test").empty());
}

} // namespace

int main() {
    TestRegionExtraction();
    TestExtractionRunLifecycle();
    TestDeathAndPrisonSequence();
    TestFileTailingAndTruncation();
    TestHotkeyParsingAndSubsystems();

    std::cout << "test_log_parser: " << g_passed << " passed, " << g_failed << " failed.\n";
    return g_failed == 0 ? 0 : 1;
}
