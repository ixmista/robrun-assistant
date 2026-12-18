#pragma once

#include <atomic>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>

namespace rr {

enum class EncoderBackend {
    None,
    Amf,    // AMD h264_amf
    Nvenc,  // NVIDIA h264_nvenc
    Qsv,    // Intel h264_qsv
    X264    // CPU libx264 ultrafast fallback
};

class ClipRecorder {
public:
    ClipRecorder();
    ~ClipRecorder();

    ClipRecorder(const ClipRecorder&) = delete;
    ClipRecorder& operator=(const ClipRecorder&) = delete;

    // OFF by default. Enabling starts the rolling segmented FFmpeg buffer;
    // disabling stops FFmpeg immediately and frees resources (0 processes when disabled).
    bool SetEnabled(bool enabled, int buffer_seconds = 30);
    bool IsEnabled() const;
    bool IsRecording() const;

    void SetBufferSeconds(int buffer_seconds);
    int GetBufferSeconds() const;

    void SetOutputDirectory(const std::filesystem::path& clips_dir);
    std::filesystem::path GetOutputDirectory() const;

    // Detects available FFmpeg hardware/software encoder (only invokes ffmpeg when called)
    EncoderBackend DetectEncoder();
    EncoderBackend GetDetectedEncoder() const;
    std::string GetEncoderName() const;
    std::string GetStatusMessage() const;

    // Stitches the last N seconds from the rolling replay buffer into clips/run_<timestamp>.mp4.
    // Returns output file path on success, or empty string if disabled/failed.
    std::filesystem::path SaveClip(const std::string& trigger_reason = "manual");

    // Stops FFmpeg cleanly and clears temp buffer directory
    void Shutdown();

    static const char* EncoderToString(EncoderBackend backend);

private:
    bool StartBufferProcessLocked();
    void StopBufferProcessLocked();
    void CleanupBufferDirLocked();
    static std::filesystem::path GetTempBufferDir();
    static bool RunProcessCaptureStdout(const std::wstring& cmd_line, std::string& out_stdout, int timeout_ms);

    mutable std::mutex mutex_;
    std::atomic<bool> enabled_{false};
    std::atomic<bool> recording_{false};
    int buffer_seconds_ = 30;
    EncoderBackend encoder_ = EncoderBackend::None;
    bool encoder_checked_ = false;
    std::string status_message_ = "Disabled";

    std::filesystem::path output_dir_;
    std::filesystem::path buffer_dir_;

    void* proc_handle_ = nullptr;   // HANDLE to child ffmpeg process
    void* stdin_write_ = nullptr;   // HANDLE to child ffmpeg stdin pipe
};

} // namespace rr
