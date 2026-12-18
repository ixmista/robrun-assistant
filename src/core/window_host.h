#pragma once

#include <cstdint>
#include <functional>
#include <string>

struct HWND__;
using HWND = HWND__*;
struct HICON__;
using HICON = HICON__*;
struct ID3D11Device;
struct ID3D11DeviceContext;
struct IDXGISwapChain;
struct ID3D11RenderTargetView;
struct ImGuiContext;
struct ImFontAtlas;

namespace rr {

enum class HotkeyAction : int {
    ToggleMenu    = 1,
    Scan          = 2,
    ToggleOverlay = 3,
    ToggleMap     = 4,
    SaveClip      = 5
};

enum class WindowRole : int {
    HudOverlay = 0, // Primary single borderless transparent topmost D3D11 overlay
    PopoutMap  = 1  // Optional 2nd-monitor detached Tactical Map window
};

struct WindowRect {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    bool valid = false;
};

struct WindowHostCallbacks {
    // Called once per ImGuiContext (HudOverlay, PopoutMap) right after ImGui Win32+DX11 init
    std::function<void(ImGuiContext*, ID3D11Device*, WindowRole)> on_imgui_context_init;
    std::function<void(HotkeyAction)> on_hotkey;
    std::function<void()> on_reopen_menu;
    std::function<void()> on_popout_map_closed;
    std::function<void()> on_quit_requested;
};

class WindowHost {
public:
    WindowHost();
    ~WindowHost();

    WindowHost(const WindowHost&) = delete;
    WindowHost& operator=(const WindowHost&) = delete;

    // Single-instance guard (bypassed in --self-test)
    static bool AcquireSingleInstance(void** out_mutex_handle);
    static void ReleaseSingleInstance(void* mutex_handle);
    static void FocusExistingInstance();

    // Parse hotkey string like "Insert", "Alt+F", "Ctrl+Shift+M", "F9" into Win32 MOD_* and VK_*
    static bool ParseHotkey(const std::string& spec, uint32_t& out_mods, uint32_t& out_vk);

    bool Init(const WindowHostCallbacks& callbacks);
    void Shutdown();

    bool RegisterHotkeys(const std::string& menu,
                         const std::string& scan,
                         const std::string& overlay,
                         const std::string& map,
                         const std::string& clip);
    void UnregisterHotkeys();

    // Overlay visibility & click-through interactive mode
    void SetOverlayVisible(bool visible);
    bool IsOverlayVisible() const { return overlay_visible_; }
    void SetOverlayInteractive(bool interactive);
    bool IsOverlayInteractive() const { return overlay_interactive_; }

    // 2nd-monitor detached Tactical Map window
    void SetPopoutMapOpen(bool open);
    bool IsPopoutMapOpen() const { return popout_.hwnd != nullptr; }

    // Game window tracking (100% read-only FindWindow/EnumWindows + GetClientRect/DwmGetWindowAttribute)
    void UpdateGameWindowTracking();
    bool IsGameWindowFound() const { return game_window_found_; }
    bool IsGameWindowFocused() const { return game_window_focused_; }
    WindowRect GetGameClientRect() const { return game_rect_; }
    WindowRect GetOverlayRect() const { return overlay_rect_; }
    HWND GetGameHwnd() const { return game_hwnd_; }
    HWND GetOverlayHwnd() const { return overlay_.hwnd; }
    ID3D11Device* GetDevice() const { return device_; }

    // Pumps Win32 messages. Returns false when user requests quit.
    bool PumpMessages();

    // Renders primary overlay (HUD + floating menu) and optional 2nd-monitor popout map.
    void RenderFrame(const std::function<void(const WindowRect& overlay_rect)>& render_overlay,
                     const std::function<void()>& render_popout_map);

    bool ShouldQuit() const { return should_quit_; }
    void RequestQuit() { should_quit_ = true; }

private:
    struct ManagedWindow {
        HWND hwnd = nullptr;
        IDXGISwapChain* swapchain = nullptr;
        ID3D11RenderTargetView* rtv = nullptr;
        ImGuiContext* imgui_ctx = nullptr;
        uint32_t width = 0;
        uint32_t height = 0;
        uint32_t pending_w = 0;
        uint32_t pending_h = 0;
        WindowRole role = WindowRole::HudOverlay;
    };

    bool CreateD3DDevice();
    bool InitManagedWindow(ManagedWindow& win,
                           const wchar_t* class_name,
                           const wchar_t* title,
                           uint32_t style,
                           uint32_t ex_style,
                           int x, int y, int w, int h,
                           bool dark_titlebar,
                           bool transparent_overlay);
    void DestroyManagedWindow(ManagedWindow& win);
    bool CreateSwapChainAndRTV(ManagedWindow& win);
    void ResizeSwapChainIfNeeded(ManagedWindow& win);
    void RenderManagedWindow(ManagedWindow& win,
                             const float clear_color[4],
                             bool vsync,
                             const std::function<void()>& draw_fn);

    void InitTrayIcon();
    void DestroyTrayIcon();
    void ShowTrayContextMenu();
    static HICON CreateStudioTrayIcon();

    void SyncOverlayGeometry();
    static WindowRect GetPrimaryWorkArea();
    static HWND FindRobRunWindow();
    static WindowRect QueryWindowClientRect(HWND hwnd);
    static void ApplyDarkTitlebar(HWND hwnd);

    static long long __stdcall OverlayWndProc(HWND hwnd, uint32_t msg, unsigned long long wparam, long long lparam);
    static long long __stdcall PopoutWndProc(HWND hwnd, uint32_t msg, unsigned long long wparam, long long lparam);
    long long HandleWndProc(ManagedWindow& win, HWND hwnd, uint32_t msg, unsigned long long wparam, long long lparam);

    WindowHostCallbacks callbacks_;
    ID3D11Device* device_ = nullptr;
    ID3D11DeviceContext* context_ = nullptr;
    ImFontAtlas* shared_font_atlas_ = nullptr;

    ManagedWindow overlay_;
    ManagedWindow popout_;

    HICON tray_icon_ = nullptr;
    bool tray_added_ = false;

    bool overlay_visible_ = true;
    bool overlay_interactive_ = false;
    bool overlay_shown_ = false;
    bool should_quit_ = false;

    HWND game_hwnd_ = nullptr;
    bool game_window_found_ = false;
    bool game_window_focused_ = false;
    WindowRect game_rect_;
    WindowRect overlay_rect_;
    uint64_t last_track_tick_ms_ = 0;
};

} // namespace rr
