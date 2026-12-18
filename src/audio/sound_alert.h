#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <vector>

struct ma_device;

namespace rr {

enum class AlertSound : uint8_t {
    TimerComplete = 0,
    ScanConfirm   = 1,
    PrisonAlert   = 2,
    ClipSaved     = 3
};

class SoundAlert {
public:
    SoundAlert();
    ~SoundAlert();

    SoundAlert(const SoundAlert&) = delete;
    SoundAlert& operator=(const SoundAlert&) = delete;

    // Initialize miniaudio playback device. Pass enable_device=false in headless self-tests.
    bool Init(bool enable_device = true);
    void Shutdown();

    void SetEnabled(bool enabled);
    bool IsEnabled() const;

    void SetVolume(float volume); // Clamped to [0.0f, 1.0f]
    float GetVolume() const;

    void Play(AlertSound sound);
    bool IsDeviceReady() const;

    // Synthesizes a chime buffer (mono float PCM at sample_rate) for testing or playback.
    static std::vector<float> SynthesizeChime(AlertSound sound, uint32_t sample_rate);

private:
    struct ActiveVoice {
        std::vector<float> samples;
        size_t cursor = 0;
    };

    static void AudioCallback(ma_device* device, void* output, const void* input, uint32_t frame_count);
    void MixAudio(float* out_stereo, uint32_t frame_count);

    ma_device* device_ = nullptr;
    uint32_t sample_rate_ = 48000;
    std::atomic<bool> device_ready_{false};
    std::atomic<bool> enabled_{true};
    std::atomic<float> volume_{0.6f};

    std::mutex voice_mutex_;
    std::vector<ActiveVoice> voices_;
};

} // namespace rr
