#include "core/window_host.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <d3d11.h>
#include <dwmapi.h>
#include <dxgi.h>
#include <shellapi.h>

#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <sstream>
#include <vector>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace rr {

namespace {

constexpr wchar_t kOverlayClassName[] = L"RobRunAssistantOverlayWnd";
constexpr wchar_t kPopoutClassName[]  = L"RobRunAssistantPopoutMapWnd";
constexpr wchar_t kSingleMutexName[]  = L"Global\\RobRunAssistant_SingleInstance";

constexpr UINT kMsgTrayIcon    = WM_APP + 1;
constexpr UINT kMsgFocusReopen = WM_APP + 2;
constexpr UINT kTrayIconId     = 1001;

constexpr UINT kCmdTrayToggleMenu = 2001;
constexpr UINT kCmdTrayScan       = 2002;
constexpr UINT kCmdTrayMap        = 2003;
constexpr UINT kCmdTrayToggleHud  = 2004;
constexpr UINT kCmdTrayQuit       = 2005;

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
constexpr DWORD kDwmwaUseImmersiveDarkMode = 20;
#else
constexpr DWORD kDwmwaUseImmersiveDarkMode = DWMWA_USE_IMMERSIVE_DARK_MODE;
#endif

struct MonitorCollector {
    std::vector<RECT> work_areas;
};

BOOL CALLBACK EnumMonitorsProc(HMONITOR hMon, HDC /*hdc*/, LPRECT /*lprc*/, LPARAM lparam) {
    auto* col = reinterpret_cast<MonitorCollector*>(lparam);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(hMon, &mi)) {
        col->work_areas.push_back(mi.rcWork);
    }
    return TRUE;
}

struct RobRunSearchCtx {
    HWND found = nullptr;
};

BOOL CALLBACK EnumRobRunWindowsProc(HWND hwnd, LPARAM lparam) {
    if (!IsWindowVisible(hwnd)) {
        return TRUE;
    }
    wchar_t title[256] = {};
    const int len = GetWindowTextW(hwnd, title, 256);
    if (len <= 0) {
        return TRUE;
    }

    // Never match our own companion windows
    wchar_t cls[128] = {};
    GetClassNameW(hwnd, cls, 128);
    if (wcsncmp(cls, L"RobRunAssistant", 15) == 0) {
        return TRUE;
    }

    std::wstring t(title);
    if (t == L"ROB RUN" || (wcscmp(cls, L"UnityWndClass") == 0 && t.find(L"ROB RUN") != std::wstring::npos)) {
        auto* ctx = reinterpret_cast<RobRunSearchCtx*>(lparam);
        ctx->found = hwnd;
        return FALSE;
    }
    return TRUE;
}

std::string ToUpperTrim(std::string s) {
    auto not_space = [](unsigned char c) { return !std::isspace(c); };
    s.erase(s.begin(), std::find_if(s.begin(), s.end(), not_space));
    s.erase(std::find_if(s.rbegin(), s.rend(), not_space).base(), s.end());
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::toupper(c));
    });
    return s;
}

} // namespace

WindowHost::WindowHost() {
    overlay_.role = WindowRole::HudOverlay;
    popout_.role = WindowRole::PopoutMap;
}

WindowHost::~WindowHost() {
    Shutdown();
}

bool WindowHost::AcquireSingleInstance(void** out_mutex_handle) {
    if (out_mutex_handle) {
        *out_mutex_handle = nullptr;
    }
    HANDLE hMutex = CreateMutexW(nullptr, TRUE, kSingleMutexName);
    if (!hMutex) {
        return true;
    }
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(hMutex);
        return false;
    }
    if (out_mutex_handle) {
        *out_mutex_handle = hMutex;
    }
    return true;
}

void WindowHost::ReleaseSingleInstance(void* mutex_handle) {
    if (mutex_handle) {
        ReleaseMutex(static_cast<HANDLE>(mutex_handle));
        CloseHandle(static_cast<HANDLE>(mutex_handle));
    }
}

void WindowHost::FocusExistingInstance() {
    HWND existing = FindWindowW(kOverlayClassName, nullptr);
    if (existing) {
        PostMessageW(existing, kMsgFocusReopen, 0, 0);
    }
}

bool WindowHost::ParseHotkey(const std::string& spec, uint32_t& out_mods, uint32_t& out_vk) {
    out_mods = 0;
    out_vk = 0;
    if (spec.empty()) {
        return false;
    }

    std::stringstream ss(spec);
    std::string token;
    std::string key_token;
    while (std::getline(ss, token, '+')) {
        std::string up = ToUpperTrim(token);
        if (up.empty()) continue;
        if (up == "ALT") {
            out_mods |= MOD_ALT;
        } else if (up == "CTRL" || up == "CONTROL") {
            out_mods |= MOD_CONTROL;
        } else if (up == "SHIFT") {
            out_mods |= MOD_SHIFT;
        } else if (up == "WIN" || up == "SUPER") {
            out_mods |= MOD_WIN;
        } else {
            key_token = up;
        }
    }

    if (key_token.empty()) {
        return false;
    }

    if (key_token.size() == 1) {
        const char c = key_token[0];
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) {
            out_vk = static_cast<uint32_t>(c);
            return true;
        }
    }

    if (key_token.size() >= 2 && key_token[0] == 'F') {
        const int fnum = std::atoi(key_token.c_str() + 1);
        if (fnum >= 1 && fnum <= 24) {
            out_vk = static_cast<uint32_t>(VK_F1 + (fnum - 1));
            return true;
        }
    }

    if (key_token == "INSERT" || key_token == "INS") { out_vk = VK_INSERT; return true; }
    if (key_token == "HOME") { out_vk = VK_HOME; return true; }
    if (key_token == "END") { out_vk = VK_END; return true; }
    if (key_token == "DELETE" || key_token == "DEL") { out_vk = VK_DELETE; return true; }
    if (key_token == "TAB") { out_vk = VK_TAB; return true; }
    if (key_token == "SPACE") { out_vk = VK_SPACE; return true; }

    return false;
}

void WindowHost::ApplyDarkTitlebar(HWND hwnd) {
    BOOL dark = TRUE;
    if (FAILED(DwmSetWindowAttribute(hwnd, kDwmwaUseImmersiveDarkMode, &dark, sizeof(dark)))) {
        DwmSetWindowAttribute(hwnd, 19, &dark, sizeof(dark));
    }
}

HICON WindowHost::CreateStudioTrayIcon() {
    // 32x32 matte obsidian (#15171C) emblem with warm heist-brass (#D4A24C) border & diamond mark
    constexpr int kSize = 32;
    BITMAPV5HEADER bi{};
    bi.bV5Size = sizeof(BITMAPV5HEADER);
    bi.bV5Width = kSize;
    bi.bV5Height = -kSize; // top-down
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask   = 0x00FF0000;
    bi.bV5GreenMask = 0x0000FF00;
    bi.bV5BlueMask  = 0x000000FF;
    bi.bV5AlphaMask = 0xFF000000;

    void* bits = nullptr;
    HDC hdc = GetDC(nullptr);
    HBITMAP color_bmp = CreateDIBSection(hdc, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, hdc);
    if (!color_bmp || !bits) {
        return LoadIconW(nullptr, IDI_APPLICATION);
    }

    auto* px = static_cast<uint32_t*>(bits);
    constexpr uint32_t kBg     = 0xFF15171C;
    constexpr uint32_t kBorder = 0xFF282C35;
    constexpr uint32_t kBrass  = 0xFFD4A24C;
    constexpr uint32_t kClear  = 0x00000000;

    for (int y = 0; y < kSize; ++y) {
        for (int x = 0; x < kSize; ++x) {
            const float dx = std::fabs(static_cast<float>(x) - 15.5f);
            const float dy = std::fabs(static_cast<float>(y) - 15.5f);

            // Rounded tile mask
            const float rx = std::max(0.0f, dx - 10.5f);
            const float ry = std::max(0.0f, dy - 10.5f);
            const float corner_d = std::sqrt(rx * rx + ry * ry);
            if (corner_d > 5.0f) {
                px[y * kSize + x] = kClear;
                continue;
            }

            uint32_t col = (corner_d > 3.7f || dx > 14.0f || dy > 14.0f) ? kBorder : kBg;

            // Crisp heist-brass geometric vault diamond emblem
            const float manhattan = dx + dy;
            if ((manhattan <= 9.2f && manhattan >= 5.6f) || manhattan <= 2.4f) {
                col = kBrass;
            }
            px[y * kSize + x] = col;
        }
    }

    HBITMAP mask_bmp = CreateBitmap(kSize, kSize, 1, 1, nullptr);
    ICONINFO ii{};
    ii.fIcon = TRUE;
    ii.hbmColor = color_bmp;
    ii.hbmMask = mask_bmp;
    HICON icon = CreateIconIndirect(&ii);

    DeleteObject(color_bmp);
    DeleteObject(mask_bmp);
    return icon ? icon : LoadIconW(nullptr, IDI_APPLICATION);
}

void WindowHost::InitTrayIcon() {
    if (!overlay_.hwnd || tray_added_) {
        return;
    }
    tray_icon_ = CreateStudioTrayIcon();

    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = overlay_.hwnd;
    nid.uID = kTrayIconId;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = kMsgTrayIcon;
    nid.hIcon = tray_icon_;
    wcsncpy_s(nid.szTip, L"ROBRUN ASSISTANT — Press INSERT for Menu", _TRUNCATE);

    if (Shell_NotifyIconW(NIM_ADD, &nid)) {
        tray_added_ = true;
    }
}

void WindowHost::DestroyTrayIcon() {
    if (tray_added_ && overlay_.hwnd) {
        NOTIFYICONDATAW nid{};
        nid.cbSize = sizeof(nid);
        nid.hWnd = overlay_.hwnd;
        nid.uID = kTrayIconId;
        Shell_NotifyIconW(NIM_DELETE, &nid);
        tray_added_ = false;
    }
    if (tray_icon_) {
        DestroyIcon(tray_icon_);
        tray_icon_ = nullptr;
    }
}

void WindowHost::ShowTrayContextMenu() {
    if (!overlay_.hwnd) return;
    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    AppendMenuW(menu, MF_STRING, kCmdTrayToggleMenu, L"Toggle Menu (INSERT)");
    AppendMenuW(menu, MF_STRING, kCmdTrayScan,       L"Scan Bag (Alt+F)");
    AppendMenuW(menu, MF_STRING, kCmdTrayMap,        L"Tactical Map (Alt+M)");
    AppendMenuW(menu, MF_STRING, kCmdTrayToggleHud,  L"Show / Hide HUD (Alt+G)");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdTrayQuit,       L"Quit ROBRUN ASSISTANT");

    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(overlay_.hwnd);
    const UINT cmd = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, pt.x, pt.y, overlay_.hwnd, nullptr);
    PostMessageW(overlay_.hwnd, WM_NULL, 0, 0);
    DestroyMenu(menu);

    switch (cmd) {
        case kCmdTrayToggleMenu:
            if (callbacks_.on_hotkey) callbacks_.on_hotkey(HotkeyAction::ToggleMenu);
            break;
        case kCmdTrayScan:
            if (callbacks_.on_hotkey) callbacks_.on_hotkey(HotkeyAction::Scan);
            break;
        case kCmdTrayMap:
            if (callbacks_.on_hotkey) callbacks_.on_hotkey(HotkeyAction::ToggleMap);
            break;
        case kCmdTrayToggleHud:
            if (callbacks_.on_hotkey) callbacks_.on_hotkey(HotkeyAction::ToggleOverlay);
            break;
        case kCmdTrayQuit:
            should_quit_ = true;
            if (callbacks_.on_quit_requested) callbacks_.on_quit_requested();
            PostQuitMessage(0);
            break;
        default:
            break;
    }
}

bool WindowHost::CreateD3DDevice() {
    UINT create_flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    const D3D_FEATURE_LEVEL feature_levels[] = {
        D3D_FEATURE_LEVEL_11_1,
        D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_1,
        D3D_FEATURE_LEVEL_10_0
    };
    D3D_FEATURE_LEVEL chosen{};

    HRESULT hr = D3D11CreateDevice(
        nullptr,
        D3D_DRIVER_TYPE_HARDWARE,
        nullptr,
        create_flags,
        feature_levels,
        static_cast<UINT>(std::size(feature_levels)),
        D3D11_SDK_VERSION,
        &device_,
        &chosen,
        &context_);

    if (FAILED(hr)) {
        hr = D3D11CreateDevice(
            nullptr,
            D3D_DRIVER_TYPE_WARP,
            nullptr,
            create_flags,
            feature_levels,
            static_cast<UINT>(std::size(feature_levels)),
            D3D11_SDK_VERSION,
            &device_,
            &chosen,
            &context_);
    }

    return SUCCEEDED(hr) && device_ != nullptr && context_ != nullptr;
}

bool WindowHost::CreateSwapChainAndRTV(ManagedWindow& win) {
    if (!device_ || !win.hwnd) {
        return false;
    }

    IDXGIDevice* dxgi_device = nullptr;
    IDXGIAdapter* dxgi_adapter = nullptr;
    IDXGIFactory* dxgi_factory = nullptr;
    if (FAILED(device_->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgi_device)))) {
        return false;
    }
    if (FAILED(dxgi_device->GetAdapter(&dxgi_adapter))) {
        dxgi_device->Release();
        return false;
    }
    if (FAILED(dxgi_adapter->GetParent(__uuidof(IDXGIFactory), reinterpret_cast<void**>(&dxgi_factory)))) {
        dxgi_adapter->Release();
        dxgi_device->Release();
        return false;
    }

    RECT rc{};
    GetClientRect(win.hwnd, &rc);
    win.width = static_cast<uint32_t>(std::max<LONG>(1, rc.right - rc.left));
    win.height = static_cast<uint32_t>(std::max<LONG>(1, rc.bottom - rc.top));

    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2;
    sd.BufferDesc.Width = win.width;
    sd.BufferDesc.Height = win.height;
    sd.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sd.BufferDesc.RefreshRate.Numerator = 60;
    sd.BufferDesc.RefreshRate.Denominator = 1;
    sd.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = win.hwnd;
    sd.SampleDesc.Count = 1;
    sd.SampleDesc.Quality = 0;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    HRESULT hr = dxgi_factory->CreateSwapChain(device_, &sd, &win.swapchain);
    dxgi_factory->MakeWindowAssociation(win.hwnd, DXGI_MWA_NO_ALT_ENTER);

    dxgi_factory->Release();
    dxgi_adapter->Release();
    dxgi_device->Release();

    if (FAILED(hr) || !win.swapchain) {
        return false;
    }

    ID3D11Texture2D* back_buffer = nullptr;
    hr = win.swapchain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back_buffer));
    if (FAILED(hr) || !back_buffer) {
        return false;
    }
    hr = device_->CreateRenderTargetView(back_buffer, nullptr, &win.rtv);
    back_buffer->Release();
    return SUCCEEDED(hr) && win.rtv != nullptr;
}

void WindowHost::ResizeSwapChainIfNeeded(ManagedWindow& win) {
    if (!win.swapchain || win.pending_w == 0 || win.pending_h == 0) {
        return;
    }
    const uint32_t new_w = win.pending_w;
    const uint32_t new_h = win.pending_h;
    win.pending_w = 0;
    win.pending_h = 0;

    if (new_w == win.width && new_h == win.height) {
        return;
    }

    if (win.rtv) {
        win.rtv->Release();
        win.rtv = nullptr;
    }

    HRESULT hr = win.swapchain->ResizeBuffers(0, new_w, new_h, DXGI_FORMAT_UNKNOWN, 0);
    if (SUCCEEDED(hr)) {
        ID3D11Texture2D* back_buffer = nullptr;
        if (SUCCEEDED(win.swapchain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back_buffer)))) {
            device_->CreateRenderTargetView(back_buffer, nullptr, &win.rtv);
            back_buffer->Release();
        }
        win.width = new_w;
        win.height = new_h;
    }
}

bool WindowHost::InitManagedWindow(ManagedWindow& win,
                                   const wchar_t* class_name,
                                   const wchar_t* title,
                                   uint32_t style,
                                   uint32_t ex_style,
                                   int x, int y, int w, int h,
                                   bool dark_titlebar,
                                   bool transparent_overlay) {
    HINSTANCE hInst = GetModuleHandleW(nullptr);
    win.hwnd = CreateWindowExW(
        ex_style,
        class_name,
        title,
        style,
        x, y, w, h,
        nullptr,
        nullptr,
        hInst,
        this);

    if (!win.hwnd) {
        return false;
    }

    if (dark_titlebar) {
        ApplyDarkTitlebar(win.hwnd);
    }

    if (transparent_overlay) {
        SetLayeredWindowAttributes(win.hwnd, RGB(0, 0, 0), 255, LWA_ALPHA);
        MARGINS margins{-1, -1, -1, -1};
        DwmExtendFrameIntoClientArea(win.hwnd, &margins);
    }

    if (!CreateSwapChainAndRTV(win)) {
        DestroyWindow(win.hwnd);
        win.hwnd = nullptr;
        return false;
    }

    win.imgui_ctx = ImGui::CreateContext(shared_font_atlas_);
    ImGui::SetCurrentContext(win.imgui_ctx);
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.IniFilename = nullptr;

    ImGui_ImplWin32_Init(win.hwnd);
    ImGui_ImplDX11_Init(device_, context_);

    if (callbacks_.on_imgui_context_init) {
        callbacks_.on_imgui_context_init(win.imgui_ctx, device_, win.role);
    }

    return true;
}

void WindowHost::DestroyManagedWindow(ManagedWindow& win) {
    if (win.imgui_ctx) {
        ImGui::SetCurrentContext(win.imgui_ctx);
        ImGui_ImplDX11_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext(win.imgui_ctx);
        win.imgui_ctx = nullptr;
    }
    if (win.rtv) {
        win.rtv->Release();
        win.rtv = nullptr;
    }
    if (win.swapchain) {
        win.swapchain->Release();
        win.swapchain = nullptr;
    }
    if (win.hwnd) {
        DestroyWindow(win.hwnd);
        win.hwnd = nullptr;
    }
    win.width = 0;
    win.height = 0;
    win.pending_w = 0;
    win.pending_h = 0;
}

WindowRect WindowHost::GetPrimaryWorkArea() {
    RECT work{};
    if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0)) {
        work.left = 0;
        work.top = 0;
        work.right = GetSystemMetrics(SM_CXSCREEN);
        work.bottom = GetSystemMetrics(SM_CYSCREEN);
    }
    WindowRect r;
    r.x = work.left;
    r.y = work.top;
    r.width = std::max<int>(640, work.right - work.left);
    r.height = std::max<int>(480, work.bottom - work.top);
    r.valid = true;
    return r;
}

bool WindowHost::Init(const WindowHostCallbacks& callbacks) {
    callbacks_ = callbacks;
    ImGui_ImplWin32_EnableDpiAwareness();

    HINSTANCE hInst = GetModuleHandleW(nullptr);
    HBRUSH dark_brush = CreateSolidBrush(RGB(14, 15, 18));

    WNDCLASSEXW wc_overlay{};
    wc_overlay.cbSize = sizeof(wc_overlay);
    wc_overlay.style = CS_HREDRAW | CS_VREDRAW;
    wc_overlay.lpfnWndProc = &WindowHost::OverlayWndProc;
    wc_overlay.hInstance = hInst;
    wc_overlay.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc_overlay.hbrBackground = nullptr;
    wc_overlay.lpszClassName = kOverlayClassName;
    RegisterClassExW(&wc_overlay);

    WNDCLASSEXW wc_popout{};
    wc_popout.cbSize = sizeof(wc_popout);
    wc_popout.style = CS_CLASSDC;
    wc_popout.lpfnWndProc = &WindowHost::PopoutWndProc;
    wc_popout.hInstance = hInst;
    wc_popout.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc_popout.hbrBackground = dark_brush;
    wc_popout.lpszClassName = kPopoutClassName;
    RegisterClassExW(&wc_popout);

    if (!CreateD3DDevice()) {
        return false;
    }

    if (!shared_font_atlas_) {
        shared_font_atlas_ = new ImFontAtlas();
    }

    // Initial overlay bounds: ROB RUN client rect if already running, otherwise primary work area
    game_hwnd_ = FindRobRunWindow();
    if (game_hwnd_) {
        game_rect_ = QueryWindowClientRect(game_hwnd_);
        game_window_found_ = game_rect_.valid;
    }
    overlay_rect_ = game_window_found_ ? game_rect_ : GetPrimaryWorkArea();

    // Single primary borderless transparent topmost D3D11 overlay (starts click-through; main.cpp calls SetOverlayInteractive(true) when menu opens)
    const DWORD overlay_ex = WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW;
    if (!InitManagedWindow(
            overlay_,
            kOverlayClassName,
            L"ROBRUN ASSISTANT",
            WS_POPUP,
            overlay_ex,
            overlay_rect_.x, overlay_rect_.y, overlay_rect_.width, overlay_rect_.height,
            false,
            true)) {
        Shutdown();
        return false;
    }

    InitTrayIcon();
    ShowWindow(overlay_.hwnd, SW_SHOWNOACTIVATE);
    overlay_shown_ = true;

    return true;
}

void WindowHost::Shutdown() {
    UnregisterHotkeys();
    DestroyTrayIcon();
    DestroyManagedWindow(popout_);
    DestroyManagedWindow(overlay_);

    if (shared_font_atlas_) {
        delete shared_font_atlas_;
        shared_font_atlas_ = nullptr;
    }
    if (context_) {
        context_->Release();
        context_ = nullptr;
    }
    if (device_) {
        device_->Release();
        device_ = nullptr;
    }

    HINSTANCE hInst = GetModuleHandleW(nullptr);
    UnregisterClassW(kPopoutClassName, hInst);
    UnregisterClassW(kOverlayClassName, hInst);
}

bool WindowHost::RegisterHotkeys(const std::string& menu,
                                 const std::string& scan,
                                 const std::string& overlay,
                                 const std::string& map,
                                 const std::string& clip) {
    UnregisterHotkeys();
    if (!overlay_.hwnd) {
        return false;
    }

    auto reg = [&](HotkeyAction action, const std::string& spec) -> bool {
        uint32_t mods = 0;
        uint32_t vk = 0;
        if (!ParseHotkey(spec, mods, vk)) {
            return false;
        }
        return RegisterHotKey(overlay_.hwnd, static_cast<int>(action), mods | MOD_NOREPEAT, vk) != FALSE;
    };

    bool ok = true;
    ok = reg(HotkeyAction::ToggleMenu, menu.empty() ? "Insert" : menu) && ok;
    ok = reg(HotkeyAction::Scan, scan) && ok;
    ok = reg(HotkeyAction::ToggleOverlay, overlay) && ok;
    ok = reg(HotkeyAction::ToggleMap, map) && ok;
    ok = reg(HotkeyAction::SaveClip, clip) && ok;
    return ok;
}

void WindowHost::UnregisterHotkeys() {
    if (!overlay_.hwnd) return;
    UnregisterHotKey(overlay_.hwnd, static_cast<int>(HotkeyAction::ToggleMenu));
    UnregisterHotKey(overlay_.hwnd, static_cast<int>(HotkeyAction::Scan));
    UnregisterHotKey(overlay_.hwnd, static_cast<int>(HotkeyAction::ToggleOverlay));
    UnregisterHotKey(overlay_.hwnd, static_cast<int>(HotkeyAction::ToggleMap));
    UnregisterHotKey(overlay_.hwnd, static_cast<int>(HotkeyAction::SaveClip));
}

void WindowHost::SetOverlayVisible(bool visible) {
    overlay_visible_ = visible;
    SyncOverlayGeometry();
}

void WindowHost::SetOverlayInteractive(bool interactive) {
    if (overlay_interactive_ == interactive) {
        return;
    }
    overlay_interactive_ = interactive;
    if (!overlay_.hwnd) {
        return;
    }

    LONG_PTR ex = GetWindowLongPtrW(overlay_.hwnd, GWL_EXSTYLE);
    if (interactive) {
        ex &= ~(static_cast<LONG_PTR>(WS_EX_TRANSPARENT) | static_cast<LONG_PTR>(WS_EX_NOACTIVATE));
    } else {
        ex |= (static_cast<LONG_PTR>(WS_EX_TRANSPARENT) | static_cast<LONG_PTR>(WS_EX_NOACTIVATE));
    }
    SetWindowLongPtrW(overlay_.hwnd, GWL_EXSTYLE, ex);

    SyncOverlayGeometry();

    SetWindowPos(overlay_.hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_FRAMECHANGED | (interactive ? SWP_SHOWWINDOW : SWP_NOACTIVATE));

    if (interactive) {
        overlay_shown_ = true;
        SetForegroundWindow(overlay_.hwnd);
        SetFocus(overlay_.hwnd);
    } else if (game_hwnd_ && IsWindow(game_hwnd_)) {
        SetForegroundWindow(game_hwnd_);
    }
}

void WindowHost::SetPopoutMapOpen(bool open) {
    if (open && !popout_.hwnd) {
        MonitorCollector col;
        EnumDisplayMonitors(nullptr, nullptr, &EnumMonitorsProc, reinterpret_cast<LPARAM>(&col));

        int px = 80, py = 80, pw = 1040, ph = 740;
        if (col.work_areas.size() >= 2) {
            const RECT& sec = col.work_areas[1];
            pw = std::min(1180, static_cast<int>((sec.right - sec.left) - 60));
            ph = std::min(820, static_cast<int>((sec.bottom - sec.top) - 60));
            px = sec.left + ((sec.right - sec.left) - pw) / 2;
            py = sec.top + ((sec.bottom - sec.top) - ph) / 2;
        }

        if (InitManagedWindow(
                popout_,
                kPopoutClassName,
                L"ROBRUN ASSISTANT — Tactical Map",
                WS_OVERLAPPEDWINDOW,
                WS_EX_APPWINDOW,
                px, py, pw, ph,
                true,
                false)) {
            ShowWindow(popout_.hwnd, SW_SHOWDEFAULT);
            UpdateWindow(popout_.hwnd);
        }
    } else if (!open && popout_.hwnd) {
        DestroyManagedWindow(popout_);
        if (overlay_.imgui_ctx) {
            ImGui::SetCurrentContext(overlay_.imgui_ctx);
            ImGui_ImplDX11_InvalidateDeviceObjects();
            ImGui_ImplDX11_CreateDeviceObjects();
        }
    }
}

HWND WindowHost::FindRobRunWindow() {
    HWND direct = FindWindowW(L"UnityWndClass", L"ROB RUN");
    if (direct && IsWindowVisible(direct)) {
        return direct;
    }
    RobRunSearchCtx ctx;
    EnumWindows(&EnumRobRunWindowsProc, reinterpret_cast<LPARAM>(&ctx));
    return ctx.found;
}

WindowRect WindowHost::QueryWindowClientRect(HWND hwnd) {
    WindowRect out;
    if (!hwnd || !IsWindow(hwnd) || IsIconic(hwnd)) {
        return out;
    }

    RECT client{};
    if (!GetClientRect(hwnd, &client)) {
        return out;
    }
    POINT tl{client.left, client.top};
    POINT br{client.right, client.bottom};
    if (!ClientToScreen(hwnd, &tl) || !ClientToScreen(hwnd, &br)) {
        return out;
    }

    RECT dwm_bounds{};
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &dwm_bounds, sizeof(dwm_bounds)))) {
        tl.x = std::max(tl.x, dwm_bounds.left);
        tl.y = std::max(tl.y, dwm_bounds.top);
        br.x = std::min(br.x, dwm_bounds.right);
        br.y = std::min(br.y, dwm_bounds.bottom);
    }

    const int w = br.x - tl.x;
    const int h = br.y - tl.y;
    if (w < 64 || h < 64) {
        return out;
    }
    out.x = tl.x;
    out.y = tl.y;
    out.width = w;
    out.height = h;
    out.valid = true;
    return out;
}

void WindowHost::UpdateGameWindowTracking() {
    const uint64_t now = GetTickCount64();
    if (now - last_track_tick_ms_ < 120) {
        return;
    }
    last_track_tick_ms_ = now;

    if (!game_hwnd_ || !IsWindow(game_hwnd_)) {
        game_hwnd_ = FindRobRunWindow();
    }

    if (game_hwnd_ && IsWindow(game_hwnd_) && IsWindowVisible(game_hwnd_)) {
        game_rect_ = QueryWindowClientRect(game_hwnd_);
        game_window_found_ = game_rect_.valid;
        HWND fg = GetForegroundWindow();
        game_window_focused_ = (fg == game_hwnd_ || fg == overlay_.hwnd);
    } else {
        game_hwnd_ = nullptr;
        game_window_found_ = false;
        game_window_focused_ = false;
        game_rect_ = WindowRect{};
    }

    SyncOverlayGeometry();
}

void WindowHost::SyncOverlayGeometry() {
    if (!overlay_.hwnd) {
        return;
    }

    // Show overlay when interactive (INS menu or Alt+M map), or when HUD is enabled
    // (if ROB RUN is running, auto-hide HUD when user Alt-Tabs away; if ROB RUN not launched yet, keep desktop HUD anchor visible)
    const bool should_show =
        overlay_interactive_ ||
        (overlay_visible_ && (!game_window_found_ || game_window_focused_));

    if (!should_show) {
        if (overlay_shown_) {
            ShowWindow(overlay_.hwnd, SW_HIDE);
            overlay_shown_ = false;
        }
        return;
    }

    const WindowRect target = game_window_found_ ? game_rect_ : GetPrimaryWorkArea();
    overlay_rect_ = target;

    RECT cur{};
    GetWindowRect(overlay_.hwnd, &cur);
    const bool moved_or_resized =
        (cur.left != target.x) ||
        (cur.top != target.y) ||
        ((cur.right - cur.left) != target.width) ||
        ((cur.bottom - cur.top) != target.height);

    if (moved_or_resized || !overlay_shown_) {
        SetWindowPos(
            overlay_.hwnd,
            HWND_TOPMOST,
            target.x,
            target.y,
            target.width,
            target.height,
            (overlay_interactive_ ? 0 : SWP_NOACTIVATE) | SWP_SHOWWINDOW);
        overlay_.pending_w = static_cast<uint32_t>(target.width);
        overlay_.pending_h = static_cast<uint32_t>(target.height);
        overlay_shown_ = true;
    }
}

bool WindowHost::PumpMessages() {
    MSG msg{};
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
        if (msg.message == WM_QUIT) {
            should_quit_ = true;
        }
    }
    return !should_quit_;
}

void WindowHost::RenderManagedWindow(ManagedWindow& win,
                                     const float clear_color[4],
                                     bool vsync,
                                     const std::function<void()>& draw_fn) {
    if (!win.hwnd || !win.swapchain || !win.imgui_ctx || !draw_fn) {
        return;
    }
    if (IsIconic(win.hwnd)) {
        return;
    }

    ResizeSwapChainIfNeeded(win);
    if (!win.rtv) {
        return;
    }

    ImGui::SetCurrentContext(win.imgui_ctx);
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();

    draw_fn();

    ImGui::Render();
    context_->OMSetRenderTargets(1, &win.rtv, nullptr);
    context_->ClearRenderTargetView(win.rtv, clear_color);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());

    win.swapchain->Present(vsync ? 1 : 0, 0);
}

void WindowHost::RenderFrame(const std::function<void(const WindowRect& overlay_rect)>& render_overlay,
                             const std::function<void()>& render_popout_map) {
    UpdateGameWindowTracking();

    constexpr float kStudioClear[4]  = {14.0f / 255.0f, 15.0f / 255.0f, 18.0f / 255.0f, 1.0f};
    constexpr float kOverlayClear[4] = {0.0f, 0.0f, 0.0f, 0.0f};

    bool rendered_any = false;

    if (overlay_shown_ && render_overlay) {
        const WindowRect rect = overlay_rect_;
        RenderManagedWindow(overlay_, kOverlayClear, true, [&]() {
            render_overlay(rect);
        });
        rendered_any = true;
    }

    if (popout_.hwnd && render_popout_map) {
        RenderManagedWindow(popout_, kStudioClear, !rendered_any, render_popout_map);
        rendered_any = true;
    }

    if (overlay_.imgui_ctx) {
        ImGui::SetCurrentContext(overlay_.imgui_ctx);
    }

    // Zero busy-wait CPU when overlay is hidden (e.g., Alt-Tabbed away from ROB RUN)
    if (!rendered_any) {
        Sleep(16);
    }
}

long long __stdcall WindowHost::OverlayWndProc(HWND hwnd, uint32_t msg, unsigned long long wparam, long long lparam) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lparam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
    auto* self = reinterpret_cast<WindowHost*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) {
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
    return self->HandleWndProc(self->overlay_, hwnd, msg, wparam, lparam);
}

long long __stdcall WindowHost::PopoutWndProc(HWND hwnd, uint32_t msg, unsigned long long wparam, long long lparam) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lparam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
    auto* self = reinterpret_cast<WindowHost*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) {
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
    return self->HandleWndProc(self->popout_, hwnd, msg, wparam, lparam);
}

long long WindowHost::HandleWndProc(ManagedWindow& win, HWND hwnd, uint32_t msg, unsigned long long wparam, long long lparam) {
    if (win.imgui_ctx) {
        ImGui::SetCurrentContext(win.imgui_ctx);
        if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, static_cast<WPARAM>(wparam), static_cast<LPARAM>(lparam))) {
            return 1;
        }
    }

    switch (msg) {
        case WM_SIZE:
            if (wparam != SIZE_MINIMIZED) {
                win.pending_w = static_cast<uint32_t>(LOWORD(lparam));
                win.pending_h = static_cast<uint32_t>(HIWORD(lparam));
            }
            return 0;

        case WM_HOTKEY:
            if (win.role == WindowRole::HudOverlay && callbacks_.on_hotkey) {
                callbacks_.on_hotkey(static_cast<HotkeyAction>(wparam));
                return 0;
            }
            break;

        case kMsgTrayIcon:
            if (win.role == WindowRole::HudOverlay) {
                const UINT ev = LOWORD(lparam);
                if (ev == WM_LBUTTONUP || ev == WM_LBUTTONDBLCLK) {
                    if (callbacks_.on_hotkey) {
                        callbacks_.on_hotkey(HotkeyAction::ToggleMenu);
                    }
                    return 0;
                }
                if (ev == WM_RBUTTONUP || ev == WM_CONTEXTMENU) {
                    ShowTrayContextMenu();
                    return 0;
                }
            }
            return 0;

        case kMsgFocusReopen:
            if (win.role == WindowRole::HudOverlay && callbacks_.on_reopen_menu) {
                callbacks_.on_reopen_menu();
            }
            return 0;

        case WM_SYSCOMMAND:
            if ((wparam & 0xfff0) == SC_KEYMENU) {
                return 0;
            }
            break;

        case WM_CLOSE:
            if (win.role == WindowRole::HudOverlay) {
                should_quit_ = true;
                if (callbacks_.on_quit_requested) {
                    callbacks_.on_quit_requested();
                }
                PostQuitMessage(0);
                return 0;
            }
            if (win.role == WindowRole::PopoutMap) {
                DestroyManagedWindow(popout_);
                if (overlay_.imgui_ctx) {
                    ImGui::SetCurrentContext(overlay_.imgui_ctx);
                    ImGui_ImplDX11_InvalidateDeviceObjects();
                    ImGui_ImplDX11_CreateDeviceObjects();
                }
                if (callbacks_.on_popout_map_closed) {
                    callbacks_.on_popout_map_closed();
                }
                return 0;
            }
            return 0;

        case WM_DESTROY:
            if (win.role == WindowRole::HudOverlay) {
                should_quit_ = true;
                PostQuitMessage(0);
            }
            return 0;

        default:
            break;
    }

    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

} // namespace rr
