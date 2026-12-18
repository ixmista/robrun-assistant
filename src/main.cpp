#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <objbase.h>

#ifndef IMGUI_DEFINE_MATH_OPERATORS
#define IMGUI_DEFINE_MATH_OPERATORS
#endif
#include "imgui.h"

#include "audio/sound_alert.h"
#include "core/log_watcher.h"
#include "core/window_host.h"
#include "data/api_sync.h"
#include "data/calculators.h"
#include "data/database.h"
#include "data/i18n.h"
#include "data/models.h"
#include "recorder/clip_recorder.h"
#include "ui/app_ui.h"
#include "ui/hud_overlay.h"
#include "ui/theme.h"
#include "vision/inventory_scanner.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>

namespace {

namespace fs = std::filesystem;

std::string PathToUtf8(const fs::path& p) {
    const auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

fs::path GetExecutableDir() {
    wchar_t buf[MAX_PATH] = {};
    const DWORD len = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (len > 0 && len < MAX_PATH) {
        return fs::path(buf).parent_path();
    }
    return fs::current_path();
}

fs::path ResolveSubdir(const fs::path& exe_dir, const wchar_t* name) {
    std::error_code ec;
    const fs::path candidates[] = {
        exe_dir / name,
        fs::current_path() / name,
        exe_dir.parent_path() / name,
        exe_dir.parent_path().parent_path() / name
    };
    for (const auto& c : candidates) {
        if (fs::exists(c, ec) && fs::is_directory(c, ec)) {
            return c;
        }
    }
    return exe_dir / name;
}

void EnsureConsoleForCli() {
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    if (hOut == nullptr || hOut == INVALID_HANDLE_VALUE || GetFileType(hOut) == FILE_TYPE_UNKNOWN) {
        if (AttachConsole(ATTACH_PARENT_PROCESS)) {
            FILE* fp = nullptr;
            freopen_s(&fp, "CONOUT$", "w", stdout);
            freopen_s(&fp, "CONOUT$", "w", stderr);
        }
    }
}

int RunSelfTest(const fs::path& exe_dir) {
    EnsureConsoleForCli();
    std::cout << "[ROBRUN ASSISTANT v2.0.0] Running headless --self-test...\n";

    const fs::path data_dir = ResolveSubdir(exe_dir, L"data");
    const fs::path assets_dir = ResolveSubdir(exe_dir, L"assets");
    const fs::path seed_db = data_dir / L"robrun_seed.sqlite";
    const fs::path i18n_dir = data_dir / L"i18n";
    const fs::path temp_db = fs::temp_directory_path() / L"robrun_selftest_tmp.sqlite";

    std::error_code ec;
    fs::remove(temp_db, ec);

    // 1. Database & Seed Integrity
    rr::Database db;
    if (!db.Open(temp_db, seed_db)) {
        std::cerr << "[FAIL] Database::Open failed: " << db.LastError() << "\n";
        return 1;
    }

    const int item_count = db.GetItemCount();
    const int heist_count = db.GetHeistCount();
    const int weapon_count = db.GetWeaponCount();
    const int coll_count = db.GetCollectionCount();
    std::cout << "  DB loaded: items=" << item_count
              << ", heists=" << heist_count
              << ", weapons=" << weapon_count
              << ", collections=" << coll_count << "\n";

    if (item_count < 400 || heist_count < 20 || weapon_count < 40 || coll_count <= 0) {
        std::cerr << "[FAIL] Unexpected seed database counts.\n";
        db.Close();
        fs::remove(temp_db, ec);
        return 2;
    }

    // Verify FFmpeg defaults OFF and INSERT menu hotkey default
    const rr::AppSettings settings = db.LoadSettings();
    if (settings.ffmpeg_enabled) {
        std::cerr << "[FAIL] ffmpeg_enabled must default to false.\n";
        db.Close();
        fs::remove(temp_db, ec);
        return 3;
    }
    uint32_t mods = 0, vk = 0;
    if (!rr::WindowHost::ParseHotkey(settings.hotkey_menu, mods, vk) || vk != VK_INSERT) {
        std::cerr << "[FAIL] hotkey_menu default must parse to VK_INSERT.\n";
        db.Close();
        fs::remove(temp_db, ec);
        return 3;
    }

    // 2. Localization (EN & TR)
    rr::I18n& i18n = rr::I18n::Instance();
    if (!i18n.LoadDirectory(i18n_dir)) {
        std::cerr << "[FAIL] I18n::LoadDirectory failed for " << PathToUtf8(i18n_dir) << "\n";
        db.Close();
        fs::remove(temp_db, ec);
        return 4;
    }
    i18n.SetLanguage("en");
    const std::string en_title = i18n.Get("app.title");
    i18n.SetLanguage("tr");
    const std::string tr_title = i18n.Get("app.title");
    if (en_title.empty() || tr_title.empty()) {
        std::cerr << "[FAIL] Empty localization strings.\n";
        db.Close();
        fs::remove(temp_db, ec);
        return 5;
    }
    std::cout << "  I18n loaded: EN & TR active.\n";

    // 3. LogWatcher real state transition + DB persistence
    rr::LogWatcher watcher;
    watcher.AttachDatabase(&db);
    watcher.ProcessLine(R"([Network] ConnectUpdater.GetAddress completed id=battle host=prod-game-eu-0-battle-g1-gcore-20.rob-run.kefir.games.)");
    watcher.ProcessLine(R"([Network] NetworkStep - Changed on "InBattle".)");
    watcher.ProcessLine(R"([Network] ConnectUpdater.GetPing completed id=battle address=178.107.11.245 ping=43)");
    watcher.AdvanceClock(42.0);
    watcher.ProcessLine(R"([Info] Change state: Idle -> KnockedOut)");
    watcher.ProcessLine(R"([Network] NetworkStep - Changed on "InRealmNotInBattle".)");

    const auto last_run = watcher.GetLastCompletedRun();
    if (!last_run || last_run->outcome != "Extracted" || last_run->avg_ping != 43 || last_run->ko_count != 1) {
        std::cerr << "[FAIL] LogWatcher run lifecycle assertion failed.\n";
        db.Close();
        fs::remove(temp_db, ec);
        return 6;
    }
    std::cout << "  LogWatcher verified: region=" << last_run->server_region
              << ", ping=" << last_run->avg_ping << "ms, outcome=" << last_run->outcome << "\n";

    // 4. Calculators sanity
    const double vps = rr::calc::ComputeValuePerSlot(6000, 2, 1);
    if (vps < 2999.0 || vps > 3001.0) {
        std::cerr << "[FAIL] ComputeValuePerSlot sanity failed.\n";
        db.Close();
        fs::remove(temp_db, ec);
        return 7;
    }
    const auto grow = rr::calc::CalculateGrowRoom(rr::calc::GrowRoomInput{});
    const auto jail = rr::calc::CalculateJailTime(rr::calc::JailInput{});
    if (grow.effective_cycle_minutes <= 0.0 || jail.effective_sentence_sec <= 0) {
        std::cerr << "[FAIL] Calculator sanity failed.\n";
        db.Close();
        fs::remove(temp_db, ec);
        return 8;
    }
    std::cout << "  Calculators verified: $/slot=" << vps
              << ", grow_cycle=" << grow.effective_cycle_minutes << "m"
              << ", jail_sec=" << jail.effective_sentence_sec << "s\n";

    // 5. Vision InventoryScanner headless evaluation sanity + icons dir check
    rr::InventoryScanner scanner;
    scanner.UpdateCatalog(db.GetAllItems());
    scanner.UpdateContext(db.GetAllCollections(), db.GetAllHeists());
    scanner.SetLanguage("en");
    const auto items = db.GetAllItems();
    if (!items.empty()) {
        rr::OcrLine synthetic_line;
        synthetic_line.text = items.front().name_en;
        synthetic_line.x = 100.0f;
        synthetic_line.y = 100.0f;
        synthetic_line.width = 120.0f;
        synthetic_line.height = 24.0f;
        const auto scan = scanner.EvaluateOcrLines({synthetic_line}, 1.0);
        if (!scan.valid || scan.boxes.empty()) {
            std::cerr << "[FAIL] InventoryScanner headless match failed.\n";
            db.Close();
            fs::remove(temp_db, ec);
            return 9;
        }
    }
    int icon_files = 0;
    const fs::path icons_dir = assets_dir / L"icons";
    if (fs::exists(icons_dir, ec)) {
        for (const auto& entry : fs::directory_iterator(icons_dir, ec)) {
            if (entry.is_regular_file(ec) && entry.path().extension() == L".png") {
                ++icon_files;
            }
        }
    }
    std::cout << "  InventoryScanner headless match verified (packaged icon PNGs=" << icon_files << ").\n";

    // 6. SoundAlert headless synthesis & ClipRecorder default-off check
    rr::SoundAlert sound;
    if (!sound.Init(false) || rr::SoundAlert::SynthesizeChime(rr::AlertSound::TimerComplete, 48000).empty()) {
        std::cerr << "[FAIL] SoundAlert headless check failed.\n";
        db.Close();
        fs::remove(temp_db, ec);
        return 10;
    }
    rr::ClipRecorder recorder;
    if (recorder.IsEnabled() || recorder.IsRecording()) {
        std::cerr << "[FAIL] ClipRecorder must start disabled with 0 processes.\n";
        db.Close();
        fs::remove(temp_db, ec);
        return 11;
    }

    db.Close();
    fs::remove(temp_db, ec);
    std::cout << "[PASS] ROBRUN ASSISTANT v2.0.0 --self-test completed cleanly (exit 0).\n";
    std::cout.flush();
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    const fs::path exe_dir = GetExecutableDir();

    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--self-test") {
            return RunSelfTest(exe_dir);
        }
    }

    // Single-instance guard (bypassed during --self-test).
    // If already running, signals existing overlay to pop open the INSERT floating menu.
    void* instance_mutex = nullptr;
    if (!rr::WindowHost::AcquireSingleInstance(&instance_mutex)) {
        rr::WindowHost::FocusExistingInstance();
        return 0;
    }

    const HRESULT com_hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    const fs::path data_dir = ResolveSubdir(exe_dir, L"data");
    const fs::path assets_dir = ResolveSubdir(exe_dir, L"assets");
    const fs::path seed_db = data_dir / L"robrun_seed.sqlite";
    const fs::path user_db = data_dir / L"robrun_companion.db";
    const fs::path i18n_dir = data_dir / L"i18n";
    const fs::path icons_dir = assets_dir / L"icons";
    const fs::path clips_dir = exe_dir / L"clips";

    // 1. Open Database & Load Settings + Translations
    rr::Database db;
    db.Open(user_db, seed_db);
    rr::AppSettings settings = db.LoadSettings();

    rr::I18n& i18n = rr::I18n::Instance();
    i18n.LoadDirectory(i18n_dir);
    i18n.SetLanguage(settings.language);
    rr::ui::ReduceMotion() = settings.reduce_motion;

    // 2. Audio Alerts & Optional FFmpeg Clip Recorder (OFF by default)
    rr::SoundAlert sound_alert;
    sound_alert.Init(true);
    sound_alert.SetEnabled(settings.sound_alerts_enabled);
    sound_alert.SetVolume(settings.sound_volume);

    rr::ClipRecorder clip_recorder;
    clip_recorder.SetOutputDirectory(clips_dir);
    if (settings.ffmpeg_enabled) {
        clip_recorder.SetEnabled(true, settings.ffmpeg_buffer_sec);
    }

    // 3. External Vision Scanner (WinRT OCR + DXGI Desktop Duplication + dHash icons)
    rr::InventoryScanner scanner;
    scanner.Initialize(icons_dir);
    scanner.UpdateCatalog(db.GetAllItems());
    scanner.UpdateContext(db.GetAllCollections(), db.GetAllHeists());
    scanner.SetLanguage(settings.language);

    // 4. Shared runtime state across async workers & overlay UI
    std::atomic<bool> scan_busy{false};
    std::atomic<bool> clip_busy{false};
    std::atomic<bool> ui_reload_requested{false};
    std::atomic<bool> hotkey_menu_requested{false};
    std::atomic<bool> reopen_menu_requested{false};
    std::atomic<bool> hotkey_scan_requested{false};
    std::atomic<bool> hotkey_overlay_requested{false};
    std::atomic<bool> hotkey_map_requested{false};
    std::atomic<bool> hotkey_clip_requested{false};
    std::atomic<bool> popout_closed_by_user{false};

    std::mutex scan_time_mutex;
    auto last_scan_time = std::chrono::steady_clock::now() - std::chrono::hours(1);

    std::thread scan_thread;
    std::thread clip_thread;

    auto join_thread = [](std::thread& t) {
        if (t.joinable()) {
            t.join();
        }
    };

    // 5. LogWatcher for real-time ROB RUN Player.log tracking
    rr::LogWatcher log_watcher;
    log_watcher.AttachDatabase(&db);
    if (!settings.custom_log_path.empty()) {
        log_watcher.SetLogPath(settings.custom_log_path);
    }

    rr::LogWatcherCallbacks log_cbs;
    log_cbs.on_run_started = [&](const rr::RunRecord&) {
        ui_reload_requested.store(true);
    };
    log_cbs.on_run_finished = [&](const rr::RunRecord&) {
        ui_reload_requested.store(true);
    };
    log_cbs.on_prison_entered = [&](int default_jail_sec) {
        sound_alert.Play(rr::AlertSound::PrisonAlert);
        bool found_active = false;
        for (auto t : db.GetAllTimers()) {
            if (t.category == "prison" && t.auto_triggered) {
                t.duration_sec = default_jail_sec;
                t.remaining_sec = default_jail_sec;
                t.active = true;
                db.UpsertTimer(t);
                found_active = true;
                break;
            }
        }
        if (!found_active) {
            rr::TimerEntry timer;
            timer.label = "Prison Sentence";
            timer.category = "prison";
            timer.duration_sec = default_jail_sec;
            timer.remaining_sec = default_jail_sec;
            timer.active = true;
            timer.auto_triggered = true;
            timer.sound_enabled = settings.sound_alerts_enabled;
            db.UpsertTimer(timer);
        }
        ui_reload_requested.store(true);
    };
    log_cbs.on_prison_exited = [&](int) {
        for (auto t : db.GetAllTimers()) {
            if (t.category == "prison" && t.auto_triggered && t.active) {
                t.active = false;
                t.remaining_sec = 0;
                db.UpsertTimer(t);
            }
        }
        ui_reload_requested.store(true);
    };
    log_watcher.SetCallbacks(std::move(log_cbs));

    // 6. Single Primary Transparent Topmost D3D11 Overlay + System Tray + Optional 2nd-Monitor Map
    rr::WindowHost window_host;
    rr::WindowHostCallbacks host_cbs;
    host_cbs.on_imgui_context_init = [&](ImGuiContext* /*ctx*/, ID3D11Device* /*dev*/, rr::WindowRole role) {
        rr::ui::ApplyStudioStyle();
        if (role == rr::WindowRole::HudOverlay) {
            rr::ui::LoadStudioFonts(PathToUtf8(assets_dir));
        }
    };
    host_cbs.on_hotkey = [&](rr::HotkeyAction action) {
        switch (action) {
            case rr::HotkeyAction::ToggleMenu:    hotkey_menu_requested.store(true); break;
            case rr::HotkeyAction::Scan:          hotkey_scan_requested.store(true); break;
            case rr::HotkeyAction::ToggleOverlay: hotkey_overlay_requested.store(true); break;
            case rr::HotkeyAction::ToggleMap:     hotkey_map_requested.store(true); break;
            case rr::HotkeyAction::SaveClip:      hotkey_clip_requested.store(true); break;
        }
    };
    host_cbs.on_reopen_menu = [&]() {
        reopen_menu_requested.store(true);
    };
    host_cbs.on_popout_map_closed = [&]() {
        popout_closed_by_user.store(true);
    };

    if (!window_host.Init(host_cbs)) {
        scanner.Shutdown();
        clip_recorder.Shutdown();
        sound_alert.Shutdown();
        db.Close();
        if (SUCCEEDED(com_hr)) CoUninitialize();
        rr::WindowHost::ReleaseSingleInstance(instance_mutex);
        return 1;
    }

    // Open compact floating menu immediately on launch for instant first-run orientation;
    // pressing INSERT anytime toggles menu_open and click-through state cleanly!
    bool menu_open = true;
    bool map_overlay_open = false;

    window_host.SetOverlayVisible(settings.overlay_visible);
    window_host.SetOverlayInteractive(true);
    window_host.RegisterHotkeys(
        settings.hotkey_menu,
        settings.hotkey_scan,
        settings.hotkey_overlay,
        settings.hotkey_map,
        settings.hotkey_clip);
    if (settings.popout_map_window) {
        window_host.SetPopoutMapOpen(true);
    }

    // 7. Compact Studio UI, Tactical Map, HUD Overlay & MetaForge Sync
    rr::ApiSync api_sync;
    rr::ui::AppUI app_ui;
    rr::ui::HudOverlay hud_overlay;
    app_ui.Initialize(db, settings, window_host.GetDevice(), PathToUtf8(assets_dir));

    auto trigger_scan_async = [&]() {
        if (scan_busy.exchange(true)) {
            return;
        }
        join_thread(scan_thread);
        HWND target_hwnd = window_host.GetGameHwnd();
        const std::string lang = settings.language;
        scan_thread = std::thread([&, target_hwnd, lang]() {
            scanner.UpdateContext(db.GetAllCollections(), db.GetAllHeists());
            scanner.SetLanguage(lang);
            const rr::ScanResult res = scanner.ScanWindow(target_hwnd);
            {
                std::lock_guard<std::mutex> lk(scan_time_mutex);
                last_scan_time = std::chrono::steady_clock::now();
            }
            if (res.valid && !res.boxes.empty()) {
                sound_alert.Play(rr::AlertSound::ScanConfirm);
            }
            scan_busy.store(false);
        });
    };

    auto trigger_clip_async = [&]() {
        if (!clip_recorder.IsEnabled() || clip_busy.exchange(true)) {
            return;
        }
        join_thread(clip_thread);
        const int run_id = log_watcher.GetActiveRunDbId();
        const int buf_sec = settings.ffmpeg_buffer_sec;
        clip_thread = std::thread([&, run_id, buf_sec]() {
            const fs::path saved = clip_recorder.SaveClip("hotkey");
            if (!saved.empty()) {
                rr::ClipRecord rec;
                rec.run_id = run_id;
                rec.created_at = rr::LogWatcher::CurrentIsoTimestamp();
                rec.file_path = PathToUtf8(saved);
                rec.duration_sec = buf_sec;
                rec.trigger_reason = "hotkey";
                db.InsertClip(rec);
                sound_alert.Play(rr::AlertSound::ClipSaved);
                ui_reload_requested.store(true);
            }
            clip_busy.store(false);
        });
    };

    auto apply_settings = [&](const rr::AppSettings& updated) {
        settings = updated;
        db.SaveSettings(settings);
        i18n.SetLanguage(settings.language);
        scanner.SetLanguage(settings.language);
        rr::ui::ReduceMotion() = settings.reduce_motion;

        sound_alert.SetEnabled(settings.sound_alerts_enabled);
        sound_alert.SetVolume(settings.sound_volume);

        window_host.SetOverlayVisible(settings.overlay_visible);
        window_host.SetPopoutMapOpen(settings.popout_map_window);
        window_host.RegisterHotkeys(
            settings.hotkey_menu,
            settings.hotkey_scan,
            settings.hotkey_overlay,
            settings.hotkey_map,
            settings.hotkey_clip);

        log_watcher.SetLogPath(settings.custom_log_path);

        if (settings.ffmpeg_enabled) {
            clip_recorder.SetEnabled(true, settings.ffmpeg_buffer_sec);
        } else if (clip_recorder.IsEnabled()) {
            clip_recorder.SetEnabled(false, settings.ffmpeg_buffer_sec);
        }
    };

    rr::ui::AppCallbacks ui_cbs;
    ui_cbs.on_trigger_scan = trigger_scan_async;
    ui_cbs.on_toggle_map_overlay = [&]() {
        map_overlay_open = !map_overlay_open;
        if (map_overlay_open) {
            menu_open = false;
            if (!settings.overlay_visible) {
                settings.overlay_visible = true;
                window_host.SetOverlayVisible(true);
            }
        }
        window_host.SetOverlayInteractive(menu_open || map_overlay_open);
    };
    ui_cbs.on_save_clip = trigger_clip_async;
    ui_cbs.on_test_chime = [&]() {
        sound_alert.Play(rr::AlertSound::TimerComplete);
    };
    ui_cbs.on_timer_finished = [&](const rr::TimerEntry& timer) {
        if (timer.sound_enabled) {
            sound_alert.Play(rr::AlertSound::TimerComplete);
        }
    };
    ui_cbs.on_settings_changed = apply_settings;
    ui_cbs.on_sync_data = [&]() {
        api_sync.StartSyncAsync(db, [&](const rr::SyncResult& res) {
            if (res.ok) {
                scanner.UpdateCatalog(db.GetAllItems());
                scanner.UpdateContext(db.GetAllCollections(), db.GetAllHeists());
                ui_reload_requested.store(true);
            }
        });
    };
    ui_cbs.on_quit = [&]() {
        window_host.RequestQuit();
    };

    // 8. Main Application Frame Loop
    auto prev_frame_time = std::chrono::steady_clock::now();
    auto last_auto_tick_time = prev_frame_time;

    while (window_host.PumpMessages()) {
        const auto now = std::chrono::steady_clock::now();
        const double dt_sec = std::min(0.25, std::chrono::duration<double>(now - prev_frame_time).count());
        prev_frame_time = now;

        // Handle global hotkeys & single-instance reopen
        if (reopen_menu_requested.exchange(false)) {
            menu_open = true;
            map_overlay_open = false;
            window_host.SetOverlayInteractive(true);
        }
        if (hotkey_menu_requested.exchange(false)) {
            if (map_overlay_open) {
                map_overlay_open = false;
                menu_open = false;
            } else {
                menu_open = !menu_open;
            }
            window_host.SetOverlayInteractive(menu_open || map_overlay_open);
        }
        if (hotkey_scan_requested.exchange(false)) {
            trigger_scan_async();
        }
        if (hotkey_overlay_requested.exchange(false)) {
            settings.overlay_visible = !settings.overlay_visible;
            if (!settings.overlay_visible) {
                menu_open = false;
                map_overlay_open = false;
                window_host.SetOverlayInteractive(false);
            }
            window_host.SetOverlayVisible(settings.overlay_visible);
            db.SaveSettings(settings);
        }
        if (hotkey_map_requested.exchange(false)) {
            map_overlay_open = !map_overlay_open;
            if (map_overlay_open) {
                menu_open = false;
                if (!settings.overlay_visible) {
                    settings.overlay_visible = true;
                    window_host.SetOverlayVisible(true);
                }
            }
            window_host.SetOverlayInteractive(menu_open || map_overlay_open);
        }
        if (hotkey_clip_requested.exchange(false)) {
            trigger_clip_async();
        }
        if (popout_closed_by_user.exchange(false)) {
            settings.popout_map_window = false;
            db.SaveSettings(settings);
        }

        // Poll Player.log & advance live run/jail counters
        log_watcher.Poll(dt_sec, window_host.IsGameWindowFound());
        const rr::GameLiveState live_state = log_watcher.GetLiveState();

        // Optional Mode C Auto-Detect scan tick (only when enabled in Settings & ROB RUN focused & menu closed)
        if (settings.scan_mode_auto && !menu_open && window_host.IsGameWindowFound() && window_host.IsGameWindowFocused()) {
            const auto ms_since_auto = std::chrono::duration_cast<std::chrono::milliseconds>(now - last_auto_tick_time).count();
            if (ms_since_auto >= std::max(500, settings.scan_interval_ms) && !scan_busy.exchange(true)) {
                last_auto_tick_time = now;
                join_thread(scan_thread);
                HWND target_hwnd = window_host.GetGameHwnd();
                rr::AppSettings settings_copy = settings;
                scan_thread = std::thread([&, target_hwnd, settings_copy]() {
                    if (scanner.TickAutoDetect(target_hwnd, settings_copy)) {
                        std::lock_guard<std::mutex> lk(scan_time_mutex);
                        last_scan_time = std::chrono::steady_clock::now();
                        const auto res = scanner.GetLastResult();
                        if (res.valid && !res.boxes.empty()) {
                            sound_alert.Play(rr::AlertSound::ScanConfirm);
                        }
                    }
                    scan_busy.store(false);
                });
            }
        }

        if (ui_reload_requested.exchange(false)) {
            app_ui.ReloadData(db);
        }

        app_ui.Tick(static_cast<float>(dt_sec), db, live_state, ui_cbs);

        const rr::ScanResult last_scan = scanner.GetLastResult();
        double seconds_since_scan = 999.0;
        {
            std::lock_guard<std::mutex> lk(scan_time_mutex);
            seconds_since_scan = std::chrono::duration<double>(now - last_scan_time).count();
        }

        // Render Single Primary Transparent Topmost Overlay (HUD + INSERT Floating Menu) & Optional 2nd-Monitor Map
        window_host.RenderFrame(
            [&](const rr::WindowRect& /*overlay_rect*/) {
                // Close menu/map smoothly on ESC when no text box or popup is active
                if ((menu_open || map_overlay_open) &&
                    !ImGui::GetIO().WantTextInput &&
                    !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId) &&
                    ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
                    menu_open = false;
                    map_overlay_open = false;
                }

                // 1. Click-through in-game HUD (status pill, INS hint, Pinned Heist Checklist, scan boxes, mini-map, Alt+M modal)
                rr::ui::HudContext hud_ctx{
                    live_state,
                    last_scan,
                    seconds_since_scan,
                    app_ui.GetTimers(),
                    app_ui.GetHeists(),
                    app_ui.GetMarkers(),
                    settings,
                    &db,
                    &app_ui.GetTacticalMap(),
                    &app_ui.GetTextureCache(),
                    &map_overlay_open,
                    menu_open
                };
                hud_overlay.Render(hud_ctx);

                // 2. Centered compact floating studio menu when toggled open via INSERT
                if (menu_open) {
                    app_ui.Render(db, settings, live_state, last_scan, &api_sync, ui_cbs, &menu_open);
                }
            },
            // Optional 2nd-Monitor Detached Tactical Map
            [&]() {
                bool popout_open = settings.popout_map_window;
                app_ui.GetTacticalMap().RenderPopoutWindow(db, app_ui.GetHeistsMutable(), settings.language, &popout_open);
                if (!popout_open) {
                    popout_closed_by_user.store(true);
                    window_host.SetPopoutMapOpen(false);
                }
            });

        // Immediately restore click-through WS_EX_TRANSPARENT | WS_EX_NOACTIVATE & game focus when menu/map closes
        const bool want_interactive = menu_open || map_overlay_open;
        if (window_host.IsOverlayInteractive() != want_interactive) {
            window_host.SetOverlayInteractive(want_interactive);
        }
    }

    // 9. Clean Shutdown
    join_thread(scan_thread);
    join_thread(clip_thread);

    clip_recorder.Shutdown();
    scanner.Shutdown();
    app_ui.Shutdown();
    window_host.Shutdown();
    sound_alert.Shutdown();
    db.Close();

    if (SUCCEEDED(com_hr)) {
        CoUninitialize();
    }
    rr::WindowHost::ReleaseSingleInstance(instance_mutex);
    return 0;
}
