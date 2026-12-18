#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace rr {

struct ScreenRect {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;

    bool IsValid() const noexcept { return width > 0 && height > 0; }
};

struct CapturedFrame {
    int width = 0;
    int height = 0;
    int stride = 0;            // bytes per row (width * 4 for BGRA8)
    int origin_x = 0;          // desktop screen X of top-left pixel
    int origin_y = 0;          // desktop screen Y of top-left pixel
    std::vector<uint8_t> bgra; // reusable BGRA8 pixel buffer (B, G, R, A)
    double capture_ms = 0.0;
    bool used_dxgi = false;

    bool IsValid() const noexcept {
        return width > 0 && height > 0 && stride >= width * 4 &&
               bgra.size() >= static_cast<size_t>(stride) * static_cast<size_t>(height);
    }
};

// 100% external, read-only Windows screen capture.
// Uses DXGI Desktop Duplication (IDXGIOutputDuplication) with automatic device-lost
// recovery and graceful Win32 BitBlt/PrintWindow fallback.
class ScreenCapture {
public:
    ScreenCapture();
    ~ScreenCapture();

    ScreenCapture(const ScreenCapture&) = delete;
    ScreenCapture& operator=(const ScreenCapture&) = delete;

    // Initializes capture for the specified monitor output index (0 = primary).
    // Returns true if either DXGI Desktop Duplication or the Win32 BitBlt fallback is ready.
    bool Initialize(int output_index = 0);
    void Shutdown();

    // Captures a screen-space rectangle into `out_frame`, reusing `out_frame.bgra`.
    bool CaptureRect(const ScreenRect& rect, CapturedFrame& out_frame);

    // Captures the client area of a target HWND (passed as void* to keep headers clean).
    // If hwnd is nullptr, captures the primary monitor.
    bool CaptureWindow(void* hwnd, CapturedFrame& out_frame);

    // Captures the full primary monitor (or initialized monitor output).
    bool CapturePrimaryMonitor(CapturedFrame& out_frame);

    // Resolves a window's screen-space client rectangle.
    static ScreenRect GetWindowClientScreenRect(void* hwnd);

    bool IsUsingDxgi() const noexcept;
    const std::string& LastError() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace rr
