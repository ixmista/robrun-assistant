#pragma once

#include "vision/screen_capture.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace rr {

struct OcrWord {
    std::string text; // UTF-8
    float x = 0.0f;   // Screen-space X
    float y = 0.0f;   // Screen-space Y
    float width = 0.0f;
    float height = 0.0f;
};

struct OcrLine {
    std::string text; // UTF-8 full recognized line
    float x = 0.0f;   // Line bounding box in screen-space coordinates
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
    std::vector<OcrWord> words;
};

struct OcrResult {
    bool ok = false;
    std::string language_tag;
    double elapsed_ms = 0.0;
    std::vector<OcrLine> lines;
};

// Native Windows 10/11 WinRT Windows.Media.Ocr wrapper.
// Zero external OCR binaries; executes WinRT async operations safely on an
// internal MTA worker thread so callers can invoke it from any thread (STA/MTA).
class OcrEngine {
public:
    OcrEngine();
    ~OcrEngine();

    OcrEngine(const OcrEngine&) = delete;
    OcrEngine& operator=(const OcrEngine&) = delete;

    // Initializes available EN ("en-US"/"en") and TR ("tr-TR"/"tr") OCR recognizers,
    // falling back cleanly to user profile languages if a language pack is not installed.
    bool Initialize();
    void Shutdown();

    bool IsAvailable() const noexcept;
    bool HasEnglish() const noexcept;
    bool HasTurkish() const noexcept;
    std::vector<std::string> AvailableLanguages() const;

    // Runs OCR on a crop within `frame` (coordinates relative to frame top-left).
    // Output word/line boxes are offset into desktop screen coordinates using
    // frame.origin_x + region.x and frame.origin_y + region.y.
    OcrResult RecognizeRegion(const CapturedFrame& frame,
                              const ScreenRect& region,
                              const std::string& preferred_lang = "",
                              bool upscale_small_text = true);

    // Runs OCR across the full captured frame.
    OcrResult RecognizeFrame(const CapturedFrame& frame,
                             const std::string& preferred_lang = "");

    // Runs OCR on an arbitrary BGRA8 buffer (useful for unit tests and cropped panels).
    OcrResult RecognizeBgra(const uint8_t* bgra,
                            int width,
                            int height,
                            int stride,
                            int screen_origin_x = 0,
                            int screen_origin_y = 0,
                            const std::string& preferred_lang = "",
                            bool upscale_small_text = false);

    const std::string& LastError() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace rr
