#include "audio/sound_alert.h"

#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_ENGINE
#define MA_NO_NODE_GRAPH
#define MA_NO_GENERATION
#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace rr {

namespace {
constexpr double kTwoPi = 6.283185307179586476925286766559;

void AddWarmTone(std::vector<float>& buf,
                 uint32_t sample_rate,
                 double start_sec,
                 double duration_sec,
                 double freq_hz,
                 double amplitude,
                 double attack_sec,
                 double decay_rate) {
    const size_t start_idx = static_cast<size_t>(start_sec * sample_rate);
    const size_t count = static_cast<size_t>(duration_sec * sample_rate);
    if (start_idx + count > buf.size()) {
        buf.resize(start_idx + count, 0.0f);
    }

    for (size_t i = 0; i < count; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(sample_rate);
        double env = std::exp(-decay_rate * t);
        if (t < attack_sec && attack_sec > 0.0) {
            const double a = t / attack_sec;
            // Smooth cosine attack to eliminate any click
            env *= 0.5 * (1.0 - std::cos(3.14159265358979323846 * a));
        }
        // Gentle tail fade in last 15ms
        const double remain = duration_sec - t;
        if (remain < 0.015) {
            env *= std::max(0.0, remain / 0.015);
        }

        // Warm studio harmonic bell: fundamental + soft 2nd + whisper 3rd harmonic
        const double s1 = std::sin(kTwoPi * freq_hz * t);
        const double s2 = 0.18 * std::sin(kTwoPi * (freq_hz * 2.0) * t) * std::exp(-decay_rate * 1.6 * t);
        const double s3 = 0.04 * std::sin(kTwoPi * (freq_hz * 3.0) * t) * std::exp(-decay_rate * 2.4 * t);

        buf[start_idx + i] += static_cast<float>(amplitude * env * (s1 + s2 + s3));
    }
}
} // namespace

SoundAlert::SoundAlert() = default;

SoundAlert::~SoundAlert() {
    Shutdown();
}

bool SoundAlert::Init(bool enable_device) {
    Shutdown();
    if (!enable_device) {
        return true;
    }

    ma_device_config config = ma_device_config_init(ma_device_type_playback);
    config.playback.format = ma_format_f32;
    config.playback.channels = 2;
    config.sampleRate = sample_rate_;
    config.dataCallback = &SoundAlert::AudioCallback;
    config.pUserData = this;

    device_ = new ma_device();
    if (ma_device_init(nullptr, &config, device_) != MA_SUCCESS) {
        delete device_;
        device_ = nullptr;
        device_ready_.store(false);
        return false;
    }

    sample_rate_ = device_->sampleRate > 0 ? device_->sampleRate : 48000;
    if (ma_device_start(device_) != MA_SUCCESS) {
        ma_device_uninit(device_);
        delete device_;
        device_ = nullptr;
        device_ready_.store(false);
        return false;
    }

    device_ready_.store(true);
    return true;
}

void SoundAlert::Shutdown() {
    device_ready_.store(false);
    if (device_) {
        ma_device_uninit(device_);
        delete device_;
        device_ = nullptr;
    }
    std::lock_guard<std::mutex> lock(voice_mutex_);
    voices_.clear();
}

void SoundAlert::SetEnabled(bool enabled) {
    enabled_.store(enabled);
}

bool SoundAlert::IsEnabled() const {
    return enabled_.load();
}

void SoundAlert::SetVolume(float volume) {
    volume_.store(std::clamp(volume, 0.0f, 1.0f));
}

float SoundAlert::GetVolume() const {
    return volume_.load();
}

bool SoundAlert::IsDeviceReady() const {
    return device_ready_.load();
}

std::vector<float> SoundAlert::SynthesizeChime(AlertSound sound, uint32_t sample_rate) {
    std::vector<float> pcm;
    switch (sound) {
        case AlertSound::TimerComplete:
            // Warm studio two-tone ascending fifth (C5 -> G5)
            AddWarmTone(pcm, sample_rate, 0.00, 0.42, 523.25, 0.42, 0.012, 6.0);
            AddWarmTone(pcm, sample_rate, 0.14, 0.52, 783.99, 0.38, 0.012, 5.2);
            break;
        case AlertSound::ScanConfirm:
            // Subtle muted brass studio ping (E5)
            AddWarmTone(pcm, sample_rate, 0.00, 0.18, 659.25, 0.30, 0.008, 13.0);
            break;
        case AlertSound::PrisonAlert:
            // Calm resonant descending fourth (A4 -> E4)
            AddWarmTone(pcm, sample_rate, 0.00, 0.38, 440.00, 0.40, 0.014, 6.5);
            AddWarmTone(pcm, sample_rate, 0.18, 0.50, 329.63, 0.36, 0.014, 5.0);
            break;
        case AlertSound::ClipSaved:
            // Crisp clean studio double-chime (G5 -> C6)
            AddWarmTone(pcm, sample_rate, 0.00, 0.20, 783.99, 0.32, 0.008, 12.0);
            AddWarmTone(pcm, sample_rate, 0.09, 0.28, 1046.50, 0.30, 0.008, 9.5);
            break;
    }

    // Soft limiter to guarantee zero clipping
    for (float& s : pcm) {
        s = std::clamp(s, -0.95f, 0.95f);
    }
    return pcm;
}

void SoundAlert::Play(AlertSound sound) {
    if (!enabled_.load() || !device_ready_.load()) {
        return;
    }

    ActiveVoice voice;
    voice.samples = SynthesizeChime(sound, sample_rate_);
    voice.cursor = 0;

    std::lock_guard<std::mutex> lock(voice_mutex_);
    if (voices_.size() >= 8) {
        voices_.erase(voices_.begin());
    }
    voices_.push_back(std::move(voice));
}

void SoundAlert::AudioCallback(ma_device* device, void* output, const void* /*input*/, uint32_t frame_count) {
    auto* self = static_cast<SoundAlert*>(device->pUserData);
    auto* out = static_cast<float*>(output);
    std::memset(out, 0, sizeof(float) * frame_count * 2);
    if (self) {
        self->MixAudio(out, frame_count);
    }
}

void SoundAlert::MixAudio(float* out_stereo, uint32_t frame_count) {
    if (!enabled_.load()) {
        return;
    }
    const float vol = volume_.load();
    if (vol <= 0.0001f) {
        return;
    }

    std::lock_guard<std::mutex> lock(voice_mutex_);
    for (auto it = voices_.begin(); it != voices_.end();) {
        const size_t remaining = it->samples.size() - it->cursor;
        const size_t to_mix = std::min<size_t>(remaining, frame_count);
        for (size_t i = 0; i < to_mix; ++i) {
            const float sample = it->samples[it->cursor + i] * vol;
            out_stereo[i * 2]     += sample;
            out_stereo[i * 2 + 1] += sample;
        }
        it->cursor += to_mix;
        if (it->cursor >= it->samples.size()) {
            it = voices_.erase(it);
        } else {
            ++it;
        }
    }

    for (uint32_t i = 0; i < frame_count * 2; ++i) {
        out_stereo[i] = std::clamp(out_stereo[i], -0.95f, 0.95f);
    }
}

} // namespace rr
