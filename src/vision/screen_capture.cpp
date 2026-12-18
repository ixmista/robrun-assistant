#include "vision/screen_capture.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <d3d11.h>
#include <dwmapi.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <cstring>

using Microsoft::WRL::ComPtr;

namespace rr {

namespace {

using SteadyClock = std::chrono::steady_clock;

double ElapsedMs(SteadyClock::time_point start) {
    return std::chrono::duration<double, std::milli>(SteadyClock::now() - start).count();
}

} // namespace

struct ScreenCapture::Impl {
    bool initialized = false;
    bool dxgi_ready = false;
    int output_index = 0;
    std::string last_error;

    // DXGI Desktop Duplication state
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<IDXGIOutputDuplication> duplication;
    ComPtr<ID3D11Texture2D> cached_desktop_tex; // GPU copy of last acquired desktop frame
    ComPtr<ID3D11Texture2D> staging_tex;        // CPU-readable staging crop texture
    int staging_w = 0;
    int staging_h = 0;
    bool has_cached_desktop = false;
    RECT output_bounds{};
    SteadyClock::time_point last_reinit_attempt{};

    // Reusable Win32 BitBlt fallback GDI objects (zero allocation churn)
    HDC mem_dc = nullptr;
    HBITMAP dib_bitmap = nullptr;
    HGDIOBJ old_obj = nullptr;
    void* dib_bits = nullptr;
    int dib_w = 0;
    int dib_h = 0;

    ~Impl() {
        ReleaseGdi();
        ReleaseDxgi();
    }

    void ReleaseDxgi() {
        staging_tex.Reset();
        cached_desktop_tex.Reset();
        duplication.Reset();
        context.Reset();
        device.Reset();
        staging_w = 0;
        staging_h = 0;
        has_cached_desktop = false;
        dxgi_ready = false;
    }

    void ReleaseGdi() {
        if (mem_dc) {
            if (old_obj) {
                SelectObject(mem_dc, old_obj);
                old_obj = nullptr;
            }
            if (dib_bitmap) {
                DeleteObject(dib_bitmap);
                dib_bitmap = nullptr;
            }
            DeleteDC(mem_dc);
            mem_dc = nullptr;
        }
        dib_bits = nullptr;
        dib_w = 0;
        dib_h = 0;
    }

    bool InitDxgiForPoint(int center_x, int center_y, bool use_index, int requested_index) {
        ReleaseDxgi();

        ComPtr<IDXGIFactory1> factory;
        HRESULT hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
        if (FAILED(hr)) {
            last_error = "CreateDXGIFactory1 failed";
            return false;
        }

        ComPtr<IDXGIAdapter1> chosen_adapter;
        ComPtr<IDXGIOutput> chosen_output;
        RECT chosen_bounds{};
        int current_output_idx = 0;

        for (UINT adapter_idx = 0; ; ++adapter_idx) {
            ComPtr<IDXGIAdapter1> adapter;
            if (factory->EnumAdapters1(adapter_idx, &adapter) == DXGI_ERROR_NOT_FOUND) {
                break;
            }
            for (UINT out_idx = 0; ; ++out_idx) {
                ComPtr<IDXGIOutput> output;
                if (adapter->EnumOutputs(out_idx, &output) == DXGI_ERROR_NOT_FOUND) {
                    break;
                }
                DXGI_OUTPUT_DESC desc{};
                if (FAILED(output->GetDesc(&desc)) || !desc.AttachedToDesktop) {
                    continue;
                }
                bool match = false;
                if (use_index) {
                    match = (current_output_idx == requested_index);
                } else {
                    match = (center_x >= desc.DesktopCoordinates.left &&
                             center_x < desc.DesktopCoordinates.right &&
                             center_y >= desc.DesktopCoordinates.top &&
                             center_y < desc.DesktopCoordinates.bottom);
                }
                if (match) {
                    chosen_adapter = adapter;
                    chosen_output = output;
                    chosen_bounds = desc.DesktopCoordinates;
                    output_index = current_output_idx;
                    break;
                }
                ++current_output_idx;
            }
            if (chosen_output) {
                break;
            }
        }

        if (!chosen_adapter || !chosen_output) {
            last_error = "No matching DXGI desktop output found";
            return false;
        }

        D3D_FEATURE_LEVEL feature_levels[] = {
            D3D_FEATURE_LEVEL_11_1,
            D3D_FEATURE_LEVEL_11_0,
            D3D_FEATURE_LEVEL_10_1,
            D3D_FEATURE_LEVEL_10_0
        };
        D3D_FEATURE_LEVEL created_level = D3D_FEATURE_LEVEL_11_0;
        UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
        hr = D3D11CreateDevice(
            chosen_adapter.Get(),
            D3D_DRIVER_TYPE_UNKNOWN,
            nullptr,
            flags,
            feature_levels,
            static_cast<UINT>(std::size(feature_levels)),
            D3D11_SDK_VERSION,
            &device,
            &created_level,
            &context);
        if (FAILED(hr)) {
            last_error = "D3D11CreateDevice failed for DXGI Desktop Duplication";
            ReleaseDxgi();
            return false;
        }

        ComPtr<IDXGIOutput1> output1;
        hr = chosen_output.As(&output1);
        if (FAILED(hr)) {
            last_error = "IDXGIOutput1 query failed";
            ReleaseDxgi();
            return false;
        }

        hr = output1->DuplicateOutput(device.Get(), &duplication);
        if (FAILED(hr)) {
            last_error = "IDXGIOutput1::DuplicateOutput unavailable (fallback to BitBlt)";
            ReleaseDxgi();
            return false;
        }

        output_bounds = chosen_bounds;
        dxgi_ready = true;
        last_error.clear();
        return true;
    }

    bool EnsureStagingTexture(int w, int h, DXGI_FORMAT format) {
        if (staging_tex && staging_w == w && staging_h == h) {
            return true;
        }
        staging_tex.Reset();
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = static_cast<UINT>(w);
        desc.Height = static_cast<UINT>(h);
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = format;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_STAGING;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        HRESULT hr = device->CreateTexture2D(&desc, nullptr, &staging_tex);
        if (FAILED(hr)) {
            last_error = "Failed to create DXGI staging texture";
            return false;
        }
        staging_w = w;
        staging_h = h;
        return true;
    }

    bool EnsureCachedDesktopTexture(const D3D11_TEXTURE2D_DESC& src_desc) {
        if (cached_desktop_tex) {
            D3D11_TEXTURE2D_DESC existing{};
            cached_desktop_tex->GetDesc(&existing);
            if (existing.Width == src_desc.Width &&
                existing.Height == src_desc.Height &&
                existing.Format == src_desc.Format) {
                return true;
            }
            cached_desktop_tex.Reset();
            has_cached_desktop = false;
        }
        D3D11_TEXTURE2D_DESC desc = src_desc;
        desc.BindFlags = 0;
        desc.MiscFlags = 0;
        desc.CPUAccessFlags = 0;
        desc.Usage = D3D11_USAGE_DEFAULT;
        HRESULT hr = device->CreateTexture2D(&desc, nullptr, &cached_desktop_tex);
        return SUCCEEDED(hr);
    }

    bool CaptureWithDxgi(const ScreenRect& rect, CapturedFrame& out_frame, SteadyClock::time_point start) {
        if (!dxgi_ready) {
            auto now = SteadyClock::now();
            if (std::chrono::duration_cast<std::chrono::milliseconds>(now - last_reinit_attempt).count() >= 2000) {
                last_reinit_attempt = now;
                InitDxgiForPoint(rect.x + rect.width / 2, rect.y + rect.height / 2, false, 0);
            }
            if (!dxgi_ready) {
                return false;
            }
        }

        // Check if requested rect fits completely within the duplicated monitor bounds.
        if (rect.x < output_bounds.left ||
            rect.y < output_bounds.top ||
            (rect.x + rect.width) > output_bounds.right ||
            (rect.y + rect.height) > output_bounds.bottom) {
            // Try switching to the monitor containing the rect center.
            const int cx = rect.x + rect.width / 2;
            const int cy = rect.y + rect.height / 2;
            if (cx < output_bounds.left || cx >= output_bounds.right ||
                cy < output_bounds.top || cy >= output_bounds.bottom) {
                InitDxgiForPoint(cx, cy, false, 0);
            }
            if (!dxgi_ready ||
                rect.x < output_bounds.left ||
                rect.y < output_bounds.top ||
                (rect.x + rect.width) > output_bounds.right ||
                (rect.y + rect.height) > output_bounds.bottom) {
                return false;
            }
        }

        DXGI_OUTDUPL_FRAME_INFO frame_info{};
        ComPtr<IDXGIResource> desktop_resource;
        HRESULT hr = duplication->AcquireNextFrame(16, &frame_info, &desktop_resource);

        ComPtr<ID3D11Texture2D> source_tex;
        bool acquired_new_frame = false;

        if (SUCCEEDED(hr)) {
            hr = desktop_resource.As(&source_tex);
            if (SUCCEEDED(hr) && source_tex) {
                acquired_new_frame = true;
                D3D11_TEXTURE2D_DESC src_desc{};
                source_tex->GetDesc(&src_desc);
                if (EnsureCachedDesktopTexture(src_desc)) {
                    context->CopyResource(cached_desktop_tex.Get(), source_tex.Get());
                    has_cached_desktop = true;
                }
            }
        } else if (hr == DXGI_ERROR_WAIT_TIMEOUT) {
            // Screen has not changed since last frame: reuse GPU cached desktop texture.
            if (has_cached_desktop && cached_desktop_tex) {
                source_tex = cached_desktop_tex;
            } else {
                return false; // Let BitBlt supply the initial static frame
            }
        } else {
            // DXGI_ERROR_ACCESS_LOST / DEVICE_REMOVED / mode change -> recover cleanly
            last_error = "DXGI Desktop Duplication lost; triggering recovery";
            last_reinit_attempt = SteadyClock::now();
            ReleaseDxgi();
            return false;
        }

        auto release_guard = [&]() {
            if (acquired_new_frame && duplication) {
                duplication->ReleaseFrame();
            }
        };

        if (!source_tex) {
            release_guard();
            return false;
        }

        D3D11_TEXTURE2D_DESC src_desc{};
        source_tex->GetDesc(&src_desc);
        if (!EnsureStagingTexture(rect.width, rect.height, src_desc.Format)) {
            release_guard();
            return false;
        }

        const int local_x = rect.x - output_bounds.left;
        const int local_y = rect.y - output_bounds.top;
        D3D11_BOX box{};
        box.left = static_cast<UINT>(std::max(0, local_x));
        box.top = static_cast<UINT>(std::max(0, local_y));
        box.right = static_cast<UINT>(std::min<int>(static_cast<int>(src_desc.Width), local_x + rect.width));
        box.bottom = static_cast<UINT>(std::min<int>(static_cast<int>(src_desc.Height), local_y + rect.height));
        box.front = 0;
        box.back = 1;

        if (box.right <= box.left || box.bottom <= box.top) {
            release_guard();
            return false;
        }

        const int copy_w = static_cast<int>(box.right - box.left);
        const int copy_h = static_cast<int>(box.bottom - box.top);

        context->CopySubresourceRegion(staging_tex.Get(), 0, 0, 0, 0, source_tex.Get(), 0, &box);
        release_guard();

        D3D11_MAPPED_SUBRESOURCE mapped{};
        hr = context->Map(staging_tex.Get(), 0, D3D11_MAP_READ, 0, &mapped);
        if (FAILED(hr)) {
            last_error = "Failed to map DXGI staging texture";
            return false;
        }

        const int dst_stride = copy_w * 4;
        const size_t total_bytes = static_cast<size_t>(dst_stride) * static_cast<size_t>(copy_h);
        if (out_frame.bgra.size() < total_bytes) {
            out_frame.bgra.resize(total_bytes);
        }

        const auto* src_bytes = static_cast<const uint8_t*>(mapped.pData);
        for (int row = 0; row < copy_h; ++row) {
            std::memcpy(out_frame.bgra.data() + static_cast<size_t>(row) * dst_stride,
                        src_bytes + static_cast<size_t>(row) * mapped.RowPitch,
                        static_cast<size_t>(dst_stride));
        }
        context->Unmap(staging_tex.Get(), 0);

        out_frame.width = copy_w;
        out_frame.height = copy_h;
        out_frame.stride = dst_stride;
        out_frame.origin_x = output_bounds.left + static_cast<int>(box.left);
        out_frame.origin_y = output_bounds.top + static_cast<int>(box.top);
        out_frame.capture_ms = ElapsedMs(start);
        out_frame.used_dxgi = true;
        return true;
    }

    bool EnsureDib(int w, int h) {
        if (mem_dc && dib_bitmap && dib_bits && dib_w == w && dib_h == h) {
            return true;
        }
        ReleaseGdi();

        HDC screen_dc = GetDC(nullptr);
        if (!screen_dc) {
            last_error = "GetDC(nullptr) failed";
            return false;
        }
        mem_dc = CreateCompatibleDC(screen_dc);
        if (!mem_dc) {
            ReleaseDC(nullptr, screen_dc);
            last_error = "CreateCompatibleDC failed";
            return false;
        }

        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = w;
        bmi.bmiHeader.biHeight = -h; // top-down DIB
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        dib_bitmap = CreateDIBSection(screen_dc, &bmi, DIB_RGB_COLORS, &dib_bits, nullptr, 0);
        ReleaseDC(nullptr, screen_dc);
        if (!dib_bitmap || !dib_bits) {
            ReleaseGdi();
            last_error = "CreateDIBSection failed";
            return false;
        }
        old_obj = SelectObject(mem_dc, dib_bitmap);
        dib_w = w;
        dib_h = h;
        return true;
    }

    bool CaptureWithBitBlt(const ScreenRect& rect, HWND hwnd, CapturedFrame& out_frame, SteadyClock::time_point start) {
        if (!rect.IsValid()) {
            last_error = "Invalid capture rectangle";
            return false;
        }
        if (!EnsureDib(rect.width, rect.height)) {
            return false;
        }

        bool blt_ok = false;
        HDC screen_dc = GetDC(nullptr);
        if (screen_dc) {
            blt_ok = (BitBlt(mem_dc, 0, 0, rect.width, rect.height,
                             screen_dc, rect.x, rect.y, SRCCOPY) != FALSE);
            ReleaseDC(nullptr, screen_dc);
        }

        // If BitBlt failed and we have an explicit HWND, try PrintWindow as final fallback.
        if (!blt_ok && hwnd && IsWindow(hwnd)) {
            blt_ok = (PrintWindow(hwnd, mem_dc, PW_CLIENTONLY | PW_RENDERFULLCONTENT) != FALSE);
        }
        if (!blt_ok) {
            last_error = "BitBlt and PrintWindow fallback failed";
            return false;
        }

        const int dst_stride = rect.width * 4;
        const size_t total_bytes = static_cast<size_t>(dst_stride) * static_cast<size_t>(rect.height);
        if (out_frame.bgra.size() < total_bytes) {
            out_frame.bgra.resize(total_bytes);
        }
        std::memcpy(out_frame.bgra.data(), dib_bits, total_bytes);

        // GDI BitBlt leaves alpha channel at 0x00; normalize alpha to 0xFF for clean BGRA8.
        uint8_t* px = out_frame.bgra.data();
        for (size_t i = 3; i < total_bytes; i += 4) {
            px[i] = 0xFF;
        }

        out_frame.width = rect.width;
        out_frame.height = rect.height;
        out_frame.stride = dst_stride;
        out_frame.origin_x = rect.x;
        out_frame.origin_y = rect.y;
        out_frame.capture_ms = ElapsedMs(start);
        out_frame.used_dxgi = false;
        return true;
    }
};

ScreenCapture::ScreenCapture() : impl_(std::make_unique<Impl>()) {}
ScreenCapture::~ScreenCapture() = default;

bool ScreenCapture::Initialize(int output_index) {
    impl_->output_index = output_index;
    impl_->initialized = true;
    // Try DXGI Desktop Duplication first; if unavailable, BitBlt fallback remains active.
    impl_->InitDxgiForPoint(0, 0, true, output_index);
    return true;
}

void ScreenCapture::Shutdown() {
    impl_->ReleaseGdi();
    impl_->ReleaseDxgi();
    impl_->initialized = false;
}

ScreenRect ScreenCapture::GetWindowClientScreenRect(void* hwnd_ptr) {
    ScreenRect r{};
    HWND hwnd = static_cast<HWND>(hwnd_ptr);
    if (!hwnd || !IsWindow(hwnd) || IsIconic(hwnd)) {
        return r;
    }
    RECT client{};
    if (!GetClientRect(hwnd, &client)) {
        return r;
    }
    POINT tl{client.left, client.top};
    POINT br{client.right, client.bottom};
    if (!ClientToScreen(hwnd, &tl) || !ClientToScreen(hwnd, &br)) {
        return r;
    }
    r.x = tl.x;
    r.y = tl.y;
    r.width = br.x - tl.x;
    r.height = br.y - tl.y;
    return r;
}

bool ScreenCapture::CaptureRect(const ScreenRect& rect, CapturedFrame& out_frame) {
    if (!impl_->initialized) {
        Initialize(0);
    }
    if (!rect.IsValid()) {
        impl_->last_error = "Invalid capture rectangle";
        return false;
    }
    const auto start = SteadyClock::now();
    if (impl_->CaptureWithDxgi(rect, out_frame, start)) {
        return true;
    }
    return impl_->CaptureWithBitBlt(rect, nullptr, out_frame, start);
}

bool ScreenCapture::CaptureWindow(void* hwnd_ptr, CapturedFrame& out_frame) {
    if (!hwnd_ptr) {
        return CapturePrimaryMonitor(out_frame);
    }
    const ScreenRect rect = GetWindowClientScreenRect(hwnd_ptr);
    if (!rect.IsValid()) {
        impl_->last_error = "Target window is invalid or minimized";
        return false;
    }
    if (!impl_->initialized) {
        Initialize(0);
    }
    const auto start = SteadyClock::now();
    if (impl_->CaptureWithDxgi(rect, out_frame, start)) {
        return true;
    }
    return impl_->CaptureWithBitBlt(rect, static_cast<HWND>(hwnd_ptr), out_frame, start);
}

bool ScreenCapture::CapturePrimaryMonitor(CapturedFrame& out_frame) {
    ScreenRect primary{};
    if (impl_->dxgi_ready) {
        primary.x = impl_->output_bounds.left;
        primary.y = impl_->output_bounds.top;
        primary.width = impl_->output_bounds.right - impl_->output_bounds.left;
        primary.height = impl_->output_bounds.bottom - impl_->output_bounds.top;
    } else {
        primary.x = 0;
        primary.y = 0;
        primary.width = GetSystemMetrics(SM_CXSCREEN);
        primary.height = GetSystemMetrics(SM_CYSCREEN);
    }
    return CaptureRect(primary, out_frame);
}

bool ScreenCapture::IsUsingDxgi() const noexcept {
    return impl_->dxgi_ready;
}

const std::string& ScreenCapture::LastError() const noexcept {
    return impl_->last_error;
}

} // namespace rr
