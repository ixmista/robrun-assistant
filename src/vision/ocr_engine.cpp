#include "vision/ocr_engine.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <robuffer.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Globalization.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Media.Ocr.h>
#include <winrt/Windows.Storage.Streams.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <functional>
#include <future>
#include <mutex>
#include <queue>
#include <thread>

namespace rr {

namespace {

using SteadyClock = std::chrono::steady_clock;

std::string WideToUtf8(const winrt::hstring& ws) {
    if (ws.empty()) {
        return {};
    }
    const int needed = WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), static_cast<int>(ws.size()),
                                           nullptr, 0, nullptr, nullptr);
    if (needed <= 0) {
        return {};
    }
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), static_cast<int>(ws.size()),
                        out.data(), needed, nullptr, nullptr);
    return out;
}

std::string ToLowerAscii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return s;
}

// Bilinear rescale of a BGRA8 buffer (ensuring opaque alpha=0xFF for WinRT OCR).
void RescaleBgra(const uint8_t* src, int src_w, int src_h, int src_stride,
                 std::vector<uint8_t>& dst, int dst_w, int dst_h) {
    dst.resize(static_cast<size_t>(dst_w) * static_cast<size_t>(dst_h) * 4u);
    const float scale_x = static_cast<float>(src_w) / static_cast<float>(dst_w);
    const float scale_y = static_cast<float>(src_h) / static_cast<float>(dst_h);

    for (int y = 0; y < dst_h; ++y) {
        const float fy = (static_cast<float>(y) + 0.5f) * scale_y - 0.5f;
        const int y0 = std::clamp(static_cast<int>(std::floor(fy)), 0, src_h - 1);
        const int y1 = std::min(y0 + 1, src_h - 1);
        const float wy = std::clamp(fy - static_cast<float>(y0), 0.0f, 1.0f);

        const uint8_t* row0 = src + static_cast<size_t>(y0) * src_stride;
        const uint8_t* row1 = src + static_cast<size_t>(y1) * src_stride;
        uint8_t* dst_row = dst.data() + static_cast<size_t>(y) * static_cast<size_t>(dst_w) * 4u;

        for (int x = 0; x < dst_w; ++x) {
            const float fx = (static_cast<float>(x) + 0.5f) * scale_x - 0.5f;
            const int x0 = std::clamp(static_cast<int>(std::floor(fx)), 0, src_w - 1);
            const int x1 = std::min(x0 + 1, src_w - 1);
            const float wx = std::clamp(fx - static_cast<float>(x0), 0.0f, 1.0f);

            const uint8_t* p00 = row0 + x0 * 4;
            const uint8_t* p10 = row0 + x1 * 4;
            const uint8_t* p01 = row1 + x0 * 4;
            const uint8_t* p11 = row1 + x1 * 4;

            for (int c = 0; c < 3; ++c) {
                const float top = static_cast<float>(p00[c]) * (1.0f - wx) + static_cast<float>(p10[c]) * wx;
                const float bot = static_cast<float>(p01[c]) * (1.0f - wx) + static_cast<float>(p11[c]) * wx;
                const float val = top * (1.0f - wy) + bot * wy;
                dst_row[x * 4 + c] = static_cast<uint8_t>(std::clamp(static_cast<int>(val + 0.5f), 0, 255));
            }
            dst_row[x * 4 + 3] = 0xFF;
        }
    }
}

} // namespace

struct OcrEngine::Impl {
    // Dedicated MTA worker thread so WinRT RecognizeAsync().get() works safely even when
    // invoked from a Win32/ImGui STA thread.
    std::thread worker;
    std::mutex queue_mutex;
    std::condition_variable queue_cv;
    std::queue<std::function<void()>> tasks;
    bool stopping = false;
    bool initialized = false;

    winrt::Windows::Media::Ocr::OcrEngine en_engine{nullptr};
    winrt::Windows::Media::Ocr::OcrEngine tr_engine{nullptr};
    winrt::Windows::Media::Ocr::OcrEngine fallback_engine{nullptr};
    std::string en_tag;
    std::string tr_tag;
    std::string fallback_tag;
    std::vector<std::string> available_langs;
    uint32_t max_image_dim = 2600;
    std::string last_error;
    std::vector<uint8_t> scratch_bgra;

    ~Impl() {
        StopWorker();
    }

    void StartWorker() {
        if (worker.joinable()) {
            return;
        }
        stopping = false;
        worker = std::thread([this]() {
            try {
                winrt::init_apartment(winrt::apartment_type::multi_threaded);
            } catch (...) {
                // Already initialized on this thread.
            }

            while (true) {
                std::function<void()> task;
                {
                    std::unique_lock<std::mutex> lock(queue_mutex);
                    queue_cv.wait(lock, [this]() { return stopping || !tasks.empty(); });
                    if (stopping && tasks.empty()) {
                        break;
                    }
                    task = std::move(tasks.front());
                    tasks.pop();
                }
                if (task) {
                    task();
                }
            }

            en_engine = nullptr;
            tr_engine = nullptr;
            fallback_engine = nullptr;
            winrt::uninit_apartment();
        });
    }

    void StopWorker() {
        if (!worker.joinable()) {
            return;
        }
        {
            std::lock_guard<std::mutex> lock(queue_mutex);
            stopping = true;
        }
        queue_cv.notify_all();
        worker.join();
    }

    template <typename Fn>
    auto DispatchSync(Fn&& fn) -> decltype(fn()) {
        using Ret = decltype(fn());
        std::packaged_task<Ret()> pkg(std::forward<Fn>(fn));
        auto fut = pkg.get_future();
        {
            std::lock_guard<std::mutex> lock(queue_mutex);
            tasks.emplace([p = std::make_shared<std::packaged_task<Ret()>>(std::move(pkg))]() {
                (*p)();
            });
        }
        queue_cv.notify_one();
        return fut.get();
    }

    bool InitOnWorker() {
        using namespace winrt::Windows::Globalization;
        using namespace winrt::Windows::Media::Ocr;

        en_engine = nullptr;
        tr_engine = nullptr;
        fallback_engine = nullptr;
        en_tag.clear();
        tr_tag.clear();
        fallback_tag.clear();
        available_langs.clear();
        last_error.clear();

        try {
            max_image_dim = winrt::Windows::Media::Ocr::OcrEngine::MaxImageDimension();
            if (max_image_dim == 0) {
                max_image_dim = 2600;
            }

            auto langs = winrt::Windows::Media::Ocr::OcrEngine::AvailableRecognizerLanguages();
            for (const auto& lang : langs) {
                const std::string tag = WideToUtf8(lang.LanguageTag());
                available_langs.push_back(tag);
                const std::string lower = ToLowerAscii(tag);

                if (!en_engine && (lower == "en-us" || lower == "en" || lower.rfind("en-", 0) == 0)) {
                    auto eng = winrt::Windows::Media::Ocr::OcrEngine::TryCreateFromLanguage(lang);
                    if (eng) {
                        en_engine = eng;
                        en_tag = tag;
                    }
                }
                if (!tr_engine && (lower == "tr-tr" || lower == "tr" || lower.rfind("tr-", 0) == 0)) {
                    auto eng = winrt::Windows::Media::Ocr::OcrEngine::TryCreateFromLanguage(lang);
                    if (eng) {
                        tr_engine = eng;
                        tr_tag = tag;
                    }
                }
            }

            // Try explicit language tags if not found during enumeration
            if (!en_engine) {
                for (const wchar_t* candidate : {L"en-US", L"en"}) {
                    Language lang(candidate);
                    if (winrt::Windows::Media::Ocr::OcrEngine::IsLanguageSupported(lang)) {
                        auto eng = winrt::Windows::Media::Ocr::OcrEngine::TryCreateFromLanguage(lang);
                        if (eng) {
                            en_engine = eng;
                            en_tag = WideToUtf8(lang.LanguageTag());
                            break;
                        }
                    }
                }
            }
            if (!tr_engine) {
                for (const wchar_t* candidate : {L"tr-TR", L"tr"}) {
                    Language lang(candidate);
                    if (winrt::Windows::Media::Ocr::OcrEngine::IsLanguageSupported(lang)) {
                        auto eng = winrt::Windows::Media::Ocr::OcrEngine::TryCreateFromLanguage(lang);
                        if (eng) {
                            tr_engine = eng;
                            tr_tag = WideToUtf8(lang.LanguageTag());
                            break;
                        }
                    }
                }
            }

            fallback_engine = winrt::Windows::Media::Ocr::OcrEngine::TryCreateFromUserProfileLanguages();
            if (fallback_engine) {
                fallback_tag = WideToUtf8(fallback_engine.RecognizerLanguage().LanguageTag());
            } else if (en_engine) {
                fallback_engine = en_engine;
                fallback_tag = en_tag;
            } else if (tr_engine) {
                fallback_engine = tr_engine;
                fallback_tag = tr_tag;
            }

            initialized = (en_engine != nullptr || tr_engine != nullptr || fallback_engine != nullptr);
            if (!initialized) {
                last_error = "No Windows OCR recognizer language packs are available on this system";
            }
            return initialized;
        } catch (const winrt::hresult_error& ex) {
            last_error = "WinRT OCR initialization error: " + WideToUtf8(ex.message());
            initialized = false;
            return false;
        } catch (...) {
            last_error = "Unknown error initializing WinRT OCR";
            initialized = false;
            return false;
        }
    }

    OcrResult RecognizeOnWorker(const uint8_t* bgra, int width, int height, int stride,
                                int screen_origin_x, int screen_origin_y,
                                const std::string& preferred_lang,
                                bool upscale_small_text) {
        using namespace winrt::Windows::Graphics::Imaging;
        using namespace winrt::Windows::Storage::Streams;

        OcrResult result{};
        const auto start = SteadyClock::now();

        if (!bgra || width <= 0 || height <= 0 || stride < width * 4) {
            last_error = "Invalid BGRA input buffer for OCR";
            return result;
        }

        winrt::Windows::Media::Ocr::OcrEngine active_engine{nullptr};
        std::string active_tag;
        const std::string pref = ToLowerAscii(preferred_lang);
        if (pref.rfind("tr", 0) == 0 && tr_engine) {
            active_engine = tr_engine;
            active_tag = tr_tag;
        } else if (pref.rfind("en", 0) == 0 && en_engine) {
            active_engine = en_engine;
            active_tag = en_tag;
        } else if (en_engine) {
            active_engine = en_engine;
            active_tag = en_tag;
        } else if (tr_engine) {
            active_engine = tr_engine;
            active_tag = tr_tag;
        } else {
            active_engine = fallback_engine;
            active_tag = fallback_tag;
        }

        if (!active_engine) {
            last_error = "OCR engine is not initialized or no language pack installed";
            return result;
        }

        try {
            // Determine scale factor: upscale tiny tooltip/header crops for better OCR,
            // or downscale oversized 4K frames to fit within MaxImageDimension.
            float scale = 1.0f;
            if (upscale_small_text && width < 640 && height < 240) {
                scale = 2.0f;
            }
            const int max_dim = static_cast<int>(max_image_dim);
            if (static_cast<int>(width * scale) > max_dim || static_cast<int>(height * scale) > max_dim) {
                const float sx = static_cast<float>(max_dim) / static_cast<float>(width);
                const float sy = static_cast<float>(max_dim) / static_cast<float>(height);
                scale = std::min(sx, sy);
            }

            const int proc_w = std::max(1, static_cast<int>(std::lround(width * scale)));
            const int proc_h = std::max(1, static_cast<int>(std::lround(height * scale)));
            const float inv_scale_x = static_cast<float>(width) / static_cast<float>(proc_w);
            const float inv_scale_y = static_cast<float>(height) / static_cast<float>(proc_h);

            const uint8_t* pixel_ptr = nullptr;
            if (proc_w != width || proc_h != height) {
                RescaleBgra(bgra, width, height, stride, scratch_bgra, proc_w, proc_h);
                pixel_ptr = scratch_bgra.data();
            } else {
                const size_t tight_size = static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;
                scratch_bgra.resize(tight_size);
                for (int row = 0; row < height; ++row) {
                    uint8_t* dst_row = scratch_bgra.data() + static_cast<size_t>(row) * width * 4u;
                    const uint8_t* src_row = bgra + static_cast<size_t>(row) * stride;
                    std::memcpy(dst_row, src_row, static_cast<size_t>(width) * 4u);
                    for (int x = 0; x < width; ++x) {
                        dst_row[x * 4 + 3] = 0xFF;
                    }
                }
                pixel_ptr = scratch_bgra.data();
            }

            const uint32_t byte_count = static_cast<uint32_t>(proc_w * proc_h * 4);
            Buffer winrt_buf(byte_count);
            winrt_buf.Length(byte_count);

            auto byte_access = winrt_buf.as<::Windows::Storage::Streams::IBufferByteAccess>();
            byte* raw_dest = nullptr;
            winrt::check_hresult(byte_access->Buffer(&raw_dest));
            std::memcpy(raw_dest, pixel_ptr, byte_count);

            SoftwareBitmap bitmap = SoftwareBitmap::CreateCopyFromBuffer(
                winrt_buf, BitmapPixelFormat::Bgra8, proc_w, proc_h, BitmapAlphaMode::Premultiplied);

            auto winrt_res = active_engine.RecognizeAsync(bitmap).get();
            bitmap.Close();

            result.ok = true;
            result.language_tag = active_tag;

            for (const auto& line : winrt_res.Lines()) {
                OcrLine out_line{};
                out_line.text = WideToUtf8(line.Text());

                bool has_box = false;
                float min_x = 0.0f, min_y = 0.0f, max_x = 0.0f, max_y = 0.0f;

                for (const auto& word : line.Words()) {
                    const auto rect = word.BoundingRect();
                    OcrWord out_word{};
                    out_word.text = WideToUtf8(word.Text());
                    out_word.x = static_cast<float>(screen_origin_x) + rect.X * inv_scale_x;
                    out_word.y = static_cast<float>(screen_origin_y) + rect.Y * inv_scale_y;
                    out_word.width = rect.Width * inv_scale_x;
                    out_word.height = rect.Height * inv_scale_y;

                    const float wx2 = out_word.x + out_word.width;
                    const float wy2 = out_word.y + out_word.height;
                    if (!has_box) {
                        min_x = out_word.x;
                        min_y = out_word.y;
                        max_x = wx2;
                        max_y = wy2;
                        has_box = true;
                    } else {
                        min_x = std::min(min_x, out_word.x);
                        min_y = std::min(min_y, out_word.y);
                        max_x = std::max(max_x, wx2);
                        max_y = std::max(max_y, wy2);
                    }
                    out_line.words.push_back(std::move(out_word));
                }

                if (has_box) {
                    out_line.x = min_x;
                    out_line.y = min_y;
                    out_line.width = std::max(0.0f, max_x - min_x);
                    out_line.height = std::max(0.0f, max_y - min_y);
                }
                result.lines.push_back(std::move(out_line));
            }

            result.elapsed_ms = std::chrono::duration<double, std::milli>(SteadyClock::now() - start).count();
            return result;
        } catch (const winrt::hresult_error& ex) {
            last_error = "WinRT OCR recognition error: " + WideToUtf8(ex.message());
            result.elapsed_ms = std::chrono::duration<double, std::milli>(SteadyClock::now() - start).count();
            return result;
        } catch (...) {
            last_error = "Unknown error during WinRT OCR recognition";
            result.elapsed_ms = std::chrono::duration<double, std::milli>(SteadyClock::now() - start).count();
            return result;
        }
    }
};

OcrEngine::OcrEngine() : impl_(std::make_unique<Impl>()) {}
OcrEngine::~OcrEngine() = default;

bool OcrEngine::Initialize() {
    impl_->StartWorker();
    return impl_->DispatchSync([this]() { return impl_->InitOnWorker(); });
}

void OcrEngine::Shutdown() {
    impl_->StopWorker();
    impl_->initialized = false;
}

bool OcrEngine::IsAvailable() const noexcept {
    return impl_->initialized;
}

bool OcrEngine::HasEnglish() const noexcept {
    return impl_->en_engine != nullptr;
}

bool OcrEngine::HasTurkish() const noexcept {
    return impl_->tr_engine != nullptr;
}

std::vector<std::string> OcrEngine::AvailableLanguages() const {
    return impl_->available_langs;
}

OcrResult OcrEngine::RecognizeRegion(const CapturedFrame& frame,
                                     const ScreenRect& region,
                                     const std::string& preferred_lang,
                                     bool upscale_small_text) {
    if (!frame.IsValid() || !region.IsValid()) {
        return {};
    }
    const int x0 = std::clamp(region.x, 0, frame.width);
    const int y0 = std::clamp(region.y, 0, frame.height);
    const int x1 = std::clamp(region.x + region.width, x0, frame.width);
    const int y1 = std::clamp(region.y + region.height, y0, frame.height);
    const int w = x1 - x0;
    const int h = y1 - y0;
    if (w <= 0 || h <= 0) {
        return {};
    }

    const uint8_t* ptr = frame.bgra.data() + static_cast<size_t>(y0) * frame.stride + static_cast<size_t>(x0) * 4u;
    return RecognizeBgra(ptr, w, h, frame.stride,
                         frame.origin_x + x0, frame.origin_y + y0,
                         preferred_lang, upscale_small_text);
}

OcrResult OcrEngine::RecognizeFrame(const CapturedFrame& frame, const std::string& preferred_lang) {
    if (!frame.IsValid()) {
        return {};
    }
    return RecognizeBgra(frame.bgra.data(), frame.width, frame.height, frame.stride,
                         frame.origin_x, frame.origin_y, preferred_lang, false);
}

OcrResult OcrEngine::RecognizeBgra(const uint8_t* bgra, int width, int height, int stride,
                                   int screen_origin_x, int screen_origin_y,
                                   const std::string& preferred_lang,
                                   bool upscale_small_text) {
    if (!impl_->initialized) {
        if (!Initialize()) {
            return {};
        }
    }
    return impl_->DispatchSync([&]() {
        return impl_->RecognizeOnWorker(bgra, width, height, stride,
                                        screen_origin_x, screen_origin_y,
                                        preferred_lang, upscale_small_text);
    });
}

const std::string& OcrEngine::LastError() const noexcept {
    return impl_->last_error;
}

} // namespace rr
