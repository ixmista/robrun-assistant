#include "recorder/clip_recorder.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <algorithm>
#include <chrono>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <vector>

namespace rr {

namespace {

constexpr int kSegmentDurationSec = 5;

std::string CurrentFileTimestamp() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t t = std::chrono::system_clock::to_time_t(now);
    std::tm tm_buf{};
    localtime_s(&tm_buf, &t);
    std::ostringstream oss;
    oss << std::put_time(&tm_buf, "%Y%m%d_%H%M%S");
    return oss.str();
}

std::string PathToUtf8(const std::filesystem::path& p) {
    const auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    if (n <= 1) return {};
    std::wstring w(static_cast<size_t>(n - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), n);
    return w;
}

} // namespace

ClipRecorder::ClipRecorder()
    : output_dir_(std::filesystem::current_path() / "clips"),
      buffer_dir_(GetTempBufferDir()) {}

ClipRecorder::~ClipRecorder() {
    Shutdown();
}

std::filesystem::path ClipRecorder::GetTempBufferDir() {
    wchar_t temp_buf[MAX_PATH] = {};
    DWORD len = GetTempPathW(MAX_PATH, temp_buf);
    if (len > 0 && len < MAX_PATH) {
        return std::filesystem::path(temp_buf) / L"RobRunAssistant" / L"buffer";
    }
    return std::filesystem::temp_directory_path() / L"RobRunAssistant" / L"buffer";
}

const char* ClipRecorder::EncoderToString(EncoderBackend backend) {
    switch (backend) {
        case EncoderBackend::Amf:   return "h264_amf";
        case EncoderBackend::Nvenc: return "h264_nvenc";
        case EncoderBackend::Qsv:   return "h264_qsv";
        case EncoderBackend::X264:  return "libx264";
        case EncoderBackend::None:
        default:                    return "none";
    }
}

bool ClipRecorder::RunProcessCaptureStdout(const std::wstring& cmd_line, std::string& out_stdout, int timeout_ms) {
    out_stdout.clear();

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE read_pipe = nullptr;
    HANDLE write_pipe = nullptr;
    if (!CreatePipe(&read_pipe, &write_pipe, &sa, 0)) {
        return false;
    }
    SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = write_pipe;
    si.hStdError = write_pipe;
    si.hStdInput = nullptr;

    PROCESS_INFORMATION pi{};
    std::wstring mutable_cmd = cmd_line;

    const BOOL ok = CreateProcessW(
        nullptr,
        mutable_cmd.data(),
        nullptr,
        nullptr,
        TRUE,
        CREATE_NO_WINDOW,
        nullptr,
        nullptr,
        &si,
        &pi);

    CloseHandle(write_pipe);

    if (!ok) {
        CloseHandle(read_pipe);
        return false;
    }

    char buf[4096];
    DWORD bytes_read = 0;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (true) {
        DWORD avail = 0;
        if (PeekNamedPipe(read_pipe, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
            if (ReadFile(read_pipe, buf, sizeof(buf), &bytes_read, nullptr) && bytes_read > 0) {
                out_stdout.append(buf, bytes_read);
            }
        } else {
            DWORD wait_res = WaitForSingleObject(pi.hProcess, 25);
            if (wait_res == WAIT_OBJECT_0) {
                // Drain remaining bytes
                while (PeekNamedPipe(read_pipe, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
                    if (ReadFile(read_pipe, buf, sizeof(buf), &bytes_read, nullptr) && bytes_read > 0) {
                        out_stdout.append(buf, bytes_read);
                    } else {
                        break;
                    }
                }
                break;
            }
            if (std::chrono::steady_clock::now() >= deadline) {
                TerminateProcess(pi.hProcess, 1);
                break;
            }
        }
    }

    DWORD exit_code = 1;
    GetExitCodeProcess(pi.hProcess, &exit_code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    CloseHandle(read_pipe);

    return exit_code == 0;
}

EncoderBackend ClipRecorder::DetectEncoder() {
    std::lock_guard<std::mutex> lock(mutex_);
    std::string output;
    if (!RunProcessCaptureStdout(L"ffmpeg -hide_banner -encoders", output, 5000)) {
        encoder_ = EncoderBackend::None;
        encoder_checked_ = true;
        status_message_ = "FFmpeg not found in PATH";
        return encoder_;
    }

    if (output.find("h264_amf") != std::string::npos) {
        encoder_ = EncoderBackend::Amf;
    } else if (output.find("h264_nvenc") != std::string::npos) {
        encoder_ = EncoderBackend::Nvenc;
    } else if (output.find("h264_qsv") != std::string::npos) {
        encoder_ = EncoderBackend::Qsv;
    } else if (output.find("libx264") != std::string::npos) {
        encoder_ = EncoderBackend::X264;
    } else {
        encoder_ = EncoderBackend::None;
    }
    encoder_checked_ = true;
    status_message_ = (encoder_ == EncoderBackend::None)
                          ? "No H.264 encoder available"
                          : std::string("Ready (") + EncoderToString(encoder_) + ")";
    return encoder_;
}

EncoderBackend ClipRecorder::GetDetectedEncoder() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return encoder_;
}

std::string ClipRecorder::GetEncoderName() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return EncoderToString(encoder_);
}

std::string ClipRecorder::GetStatusMessage() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return status_message_;
}

void ClipRecorder::SetOutputDirectory(const std::filesystem::path& clips_dir) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!clips_dir.empty()) {
        output_dir_ = clips_dir;
    }
}

std::filesystem::path ClipRecorder::GetOutputDirectory() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return output_dir_;
}

void ClipRecorder::SetBufferSeconds(int buffer_seconds) {
    const int clamped = std::clamp(buffer_seconds, 10, 180);
    std::lock_guard<std::mutex> lock(mutex_);
    if (buffer_seconds_ == clamped) {
        return;
    }
    buffer_seconds_ = clamped;
    if (enabled_.load() && recording_.load()) {
        StopBufferProcessLocked();
        StartBufferProcessLocked();
    }
}

int ClipRecorder::GetBufferSeconds() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return buffer_seconds_;
}

bool ClipRecorder::SetEnabled(bool enabled, int buffer_seconds) {
    const int clamped = std::clamp(buffer_seconds, 10, 180);
    if (!enabled) {
        std::lock_guard<std::mutex> lock(mutex_);
        buffer_seconds_ = clamped;
        enabled_.store(false);
        StopBufferProcessLocked();
        CleanupBufferDirLocked();
        status_message_ = "Disabled";
        return true;
    }

    // Detect encoder outside lock if not yet checked
    if (!encoder_checked_) {
        DetectEncoder();
    }

    std::lock_guard<std::mutex> lock(mutex_);
    buffer_seconds_ = clamped;
    if (encoder_ == EncoderBackend::None) {
        enabled_.store(false);
        return false;
    }

    enabled_.store(true);
    if (recording_.load()) {
        return true;
    }
    return StartBufferProcessLocked();
}

bool ClipRecorder::IsEnabled() const {
    return enabled_.load();
}

bool ClipRecorder::IsRecording() const {
    return recording_.load();
}

bool ClipRecorder::StartBufferProcessLocked() {
    StopBufferProcessLocked();

    std::error_code ec;
    std::filesystem::create_directories(buffer_dir_, ec);
    CleanupBufferDirLocked();

    const int segment_wrap = std::max(4, (buffer_seconds_ / kSegmentDurationSec) + 3);
    const std::wstring seg_pattern = (buffer_dir_ / L"seg_%03d.ts").wstring();

    std::wstring codec_args;
    switch (encoder_) {
        case EncoderBackend::Amf:
            codec_args = L"-c:v h264_amf -usage ultralowlatency -quality speed -b:v 8000k";
            break;
        case EncoderBackend::Nvenc:
            codec_args = L"-c:v h264_nvenc -preset p1 -tune ll -b:v 8000k";
            break;
        case EncoderBackend::Qsv:
            codec_args = L"-c:v h264_qsv -preset veryfast -b:v 8000k";
            break;
        case EncoderBackend::X264:
        default:
            codec_args = L"-c:v libx264 -preset ultrafast -tune zerolatency -crf 24";
            break;
    }

    std::wostringstream cmd;
    cmd << L"ffmpeg -y -hide_banner -loglevel error "
        << L"-f gdigrab -framerate 30 -draw_mouse 1 -i desktop "
        << codec_args
        << L" -pix_fmt yuv420p -g 30 "
        << L"-f segment -segment_time " << kSegmentDurationSec
        << L" -segment_wrap " << segment_wrap
        << L" -reset_timestamps 1 \"" << seg_pattern << L"\"";

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE stdin_read = nullptr;
    HANDLE stdin_write = nullptr;
    if (!CreatePipe(&stdin_read, &stdin_write, &sa, 0)) {
        status_message_ = "Failed to create recorder pipe";
        return false;
    }
    SetHandleInformation(stdin_write, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdInput = stdin_read;
    si.hStdOutput = nullptr;
    si.hStdError = nullptr;

    PROCESS_INFORMATION pi{};
    std::wstring cmd_str = cmd.str();

    const BOOL ok = CreateProcessW(
        nullptr,
        cmd_str.data(),
        nullptr,
        nullptr,
        TRUE,
        CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS,
        nullptr,
        nullptr,
        &si,
        &pi);

    CloseHandle(stdin_read);

    if (!ok) {
        CloseHandle(stdin_write);
        status_message_ = "Failed to launch ffmpeg";
        recording_.store(false);
        return false;
    }

    CloseHandle(pi.hThread);
    proc_handle_ = pi.hProcess;
    stdin_write_ = stdin_write;
    recording_.store(true);
    status_message_ = std::string("Buffering (") + EncoderToString(encoder_) + ")";
    return true;
}

void ClipRecorder::StopBufferProcessLocked() {
    recording_.store(false);
    if (stdin_write_) {
        const char quit_cmd[] = "q\n";
        DWORD written = 0;
        WriteFile(static_cast<HANDLE>(stdin_write_), quit_cmd, 2, &written, nullptr);
        CloseHandle(static_cast<HANDLE>(stdin_write_));
        stdin_write_ = nullptr;
    }
    if (proc_handle_) {
        HANDLE h = static_cast<HANDLE>(proc_handle_);
        if (WaitForSingleObject(h, 1500) == WAIT_TIMEOUT) {
            TerminateProcess(h, 0);
            WaitForSingleObject(h, 500);
        }
        CloseHandle(h);
        proc_handle_ = nullptr;
    }
}

void ClipRecorder::CleanupBufferDirLocked() {
    std::error_code ec;
    if (!std::filesystem::exists(buffer_dir_, ec)) {
        return;
    }
    for (const auto& entry : std::filesystem::directory_iterator(buffer_dir_, ec)) {
        std::filesystem::remove(entry.path(), ec);
    }
}

std::filesystem::path ClipRecorder::SaveClip(const std::string& /*trigger_reason*/) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!enabled_.load() || !recording_.load()) {
        return {};
    }

    std::error_code ec;
    std::filesystem::create_directories(output_dir_, ec);

    struct SegInfo {
        std::filesystem::path path;
        std::filesystem::file_time_type mtime;
    };
    std::vector<SegInfo> segments;
    for (const auto& entry : std::filesystem::directory_iterator(buffer_dir_, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        if (entry.path().extension() != L".ts") continue;
        if (entry.file_size(ec) == 0) continue;
        segments.push_back({entry.path(), entry.last_write_time(ec)});
    }

    if (segments.empty()) {
        status_message_ = "Replay buffer warming up";
        return {};
    }

    std::sort(segments.begin(), segments.end(), [](const SegInfo& a, const SegInfo& b) {
        return a.mtime < b.mtime;
    });

    const size_t max_segments = static_cast<size_t>(std::max(1, (buffer_seconds_ + kSegmentDurationSec - 1) / kSegmentDurationSec));
    if (segments.size() > max_segments) {
        segments.erase(segments.begin(), segments.end() - static_cast<std::ptrdiff_t>(max_segments));
    }

    const std::filesystem::path list_path = buffer_dir_ / L"concat_list.txt";
    {
        std::ofstream ofs(list_path, std::ios::binary | std::ios::trunc);
        if (!ofs) {
            return {};
        }
        for (const auto& seg : segments) {
            std::string p = PathToUtf8(seg.path);
            std::replace(p.begin(), p.end(), '\\', '/');
            ofs << "file '" << p << "'\n";
        }
    }

    const std::filesystem::path out_file = output_dir_ / ("run_" + CurrentFileTimestamp() + ".mp4");

    std::wostringstream cmd;
    cmd << L"ffmpeg -y -hide_banner -loglevel error "
        << L"-f concat -safe 0 -i \"" << list_path.wstring() << L"\" "
        << L"-c copy -movflags +faststart \"" << out_file.wstring() << L"\"";

    std::string stdout_unused;
    if (!RunProcessCaptureStdout(cmd.str(), stdout_unused, 15000)) {
        status_message_ = "Clip export failed";
        return {};
    }

    if (!std::filesystem::exists(out_file, ec) || std::filesystem::file_size(out_file, ec) == 0) {
        status_message_ = "Clip export empty";
        return {};
    }

    status_message_ = "Saved " + PathToUtf8(out_file.filename());
    return out_file;
}

void ClipRecorder::Shutdown() {
    std::lock_guard<std::mutex> lock(mutex_);
    enabled_.store(false);
    StopBufferProcessLocked();
    CleanupBufferDirLocked();
    status_message_ = "Disabled";
}

} // namespace rr
