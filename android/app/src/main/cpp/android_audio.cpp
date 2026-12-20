// Low-latency Android AAudio backend for XAudio2 output.
// Uses a lock-free SPSC stereo ring buffer so the game's audio thread never stalls waiting on
// the hardware mixer, with automatic 5.1 -> Stereo/Mono downmix and soft limiting.
#include "audio/xaudio2.h"

#include <aaudio/AAudio.h>
#include <android/log.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <vector>

#define AUDIO_LOGI(...) __android_log_print(ANDROID_LOG_INFO, "DarknessAudio", __VA_ARGS__)
#define AUDIO_LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "DarknessAudio", __VA_ARGS__)

namespace audio {

namespace {

constexpr size_t kRingFrames = 16384;  // ~341 ms buffer ceiling, target ~20-40 ms queued
constexpr uint32_t kFrameBlock = 256;
constexpr uint32_t kOutChannels = 2;

std::atomic<uint32_t> g_output_mode{kOutputAuto};
std::atomic<bool> g_paused{false};
std::atomic<float> g_master_volume{1.0f};
std::atomic<bool> g_low_latency{true};

AAudioStream* g_stream = nullptr;
bool g_opened = false;

// Lock-free SPSC interleaved stereo ring buffer
float g_ring[kRingFrames * kOutChannels];
std::atomic<size_t> g_write_pos{0};
std::atomic<size_t> g_read_pos{0};

inline float SoftClip(float x) {
    if (x > 1.0f) return 1.0f;
    if (x < -1.0f) return -1.0f;
    return x;
}

inline size_t AvailableRead() {
    size_t w = g_write_pos.load(std::memory_order_acquire);
    size_t r = g_read_pos.load(std::memory_order_relaxed);
    return w - r;
}

inline size_t AvailableWrite() {
    size_t w = g_write_pos.load(std::memory_order_relaxed);
    size_t r = g_read_pos.load(std::memory_order_acquire);
    return kRingFrames - (w - r);
}

void PushStereoFrame(float l, float r, float vol) {
    if (g_output_mode.load(std::memory_order_relaxed) == kOutputMono) {
        float m = (l + r) * 0.5f;
        l = r = m;
    }
    size_t w = g_write_pos.load(std::memory_order_relaxed);
    size_t idx = (w % kRingFrames) * kOutChannels;
    g_ring[idx] = SoftClip(l * vol);
    g_ring[idx + 1] = SoftClip(r * vol);
    g_write_pos.store(w + 1, std::memory_order_release);
}

aaudio_data_callback_result_t DataCallback(AAudioStream* /*stream*/, void* /*user_data*/,
                                           void* audio_data, int32_t num_frames) {
    auto* out = static_cast<float*>(audio_data);
    if (g_paused.load(std::memory_order_relaxed) || num_frames <= 0) {
        std::memset(out, 0, size_t(std::max(0, num_frames)) * kOutChannels * sizeof(float));
        return AAUDIO_CALLBACK_RESULT_CONTINUE;
    }
    size_t r = g_read_pos.load(std::memory_order_relaxed);
    size_t avail = g_write_pos.load(std::memory_order_acquire) - r;
    size_t take = std::min(size_t(num_frames), avail);
    for (size_t i = 0; i < take; ++i) {
        size_t idx = ((r + i) % kRingFrames) * kOutChannels;
        out[i * 2] = g_ring[idx];
        out[i * 2 + 1] = g_ring[idx + 1];
    }
    g_read_pos.store(r + take, std::memory_order_release);
    if (take < size_t(num_frames)) {
        std::memset(out + take * kOutChannels, 0, (size_t(num_frames) - take) * kOutChannels * sizeof(float));
    }
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
}

void ErrorCallback(AAudioStream* /*stream*/, void* /*user_data*/, aaudio_result_t error) {
    AUDIO_LOGE("AAudio error %d (%s); stream will reopen on next submit",
               int(error), AAudio_convertResultToText(error));
    g_opened = false;
}

// Lightweight Schroeder-style algorithmic reverb fallback for XAudio2 I3DL2 voices
class SimpleReverb : public Reverb {
public:
    SimpleReverb(uint32_t in_ch, uint32_t out_ch) : in_ch_(in_ch), out_ch_(out_ch) {
        delays_.assign(4800, 0.0f);  // 100 ms ring
    }
    uint32_t InChannels() const override { return in_ch_; }
    uint32_t OutChannels() const override { return out_ch_; }
    void Set(const I3dl2& p) override {
        float room_norm = std::clamp(float(p.room + 10000) / 10000.0f, 0.0f, 1.0f);
        wet_ = std::clamp(room_norm * 0.28f, 0.0f, 0.35f);
        feedback_ = std::clamp(p.decay * 0.16f, 0.15f, 0.65f);
    }
    void Process(const float* in, float* out, uint32_t frames) override {
        const size_t n = delays_.size();
        for (uint32_t f = 0; f < frames; ++f) {
            float mono = 0.0f;
            for (uint32_t c = 0; c < in_ch_; ++c) mono += in[f * in_ch_ + c];
            mono /= float(std::max(1u, in_ch_));
            float delayed = delays_[pos_];
            delays_[pos_] = mono + delayed * feedback_;
            pos_ = (pos_ + 1) % n;
            for (uint32_t c = 0; c < out_ch_; ++c) {
                float dry = c < in_ch_ ? in[f * in_ch_ + c] : mono;
                out[f * out_ch_ + c] = dry * (1.0f - wet_) + delayed * wet_;
            }
        }
    }

private:
    uint32_t in_ch_;
    uint32_t out_ch_;
    float wet_ = 0.12f;
    float feedback_ = 0.35f;
    size_t pos_ = 0;
    std::vector<float> delays_;
};

}  // namespace

void SetAndroidMasterVolume(float volume) {
    g_master_volume.store(std::clamp(volume, 0.0f, 1.0f), std::memory_order_relaxed);
}

void SetAndroidLowLatency(bool low_latency) {
    g_low_latency.store(low_latency, std::memory_order_relaxed);
}

bool OpenOutput() {
    if (g_opened && g_stream) return true;
    if (g_stream) {
        AAudioStream_close(g_stream);
        g_stream = nullptr;
    }

    AAudioStreamBuilder* builder = nullptr;
    if (AAudio_createStreamBuilder(&builder) != AAUDIO_OK || !builder) {
        AUDIO_LOGE("Failed to create AAudioStreamBuilder");
        return false;
    }

    AAudioStreamBuilder_setDirection(builder, AAUDIO_DIRECTION_OUTPUT);
    AAudioStreamBuilder_setSampleRate(builder, int32_t(kOutputRate));
    AAudioStreamBuilder_setChannelCount(builder, int32_t(kOutChannels));
    AAudioStreamBuilder_setFormat(builder, AAUDIO_FORMAT_PCM_FLOAT);
    AAudioStreamBuilder_setSharingMode(builder, AAUDIO_SHARING_MODE_SHARED);
    AAudioStreamBuilder_setPerformanceMode(
        builder, g_low_latency.load() ? AAUDIO_PERFORMANCE_MODE_LOW_LATENCY : AAUDIO_PERFORMANCE_MODE_NONE);
#if __ANDROID_API__ >= 28
    AAudioStreamBuilder_setUsage(builder, AAUDIO_USAGE_GAME);
    AAudioStreamBuilder_setContentType(builder, AAUDIO_CONTENT_TYPE_MOVIE);
#endif
    AAudioStreamBuilder_setDataCallback(builder, DataCallback, nullptr);
    AAudioStreamBuilder_setErrorCallback(builder, ErrorCallback, nullptr);

    aaudio_result_t r = AAudioStreamBuilder_openStream(builder, &g_stream);
    AAudioStreamBuilder_delete(builder);
    if (r != AAUDIO_OK || !g_stream) {
        AUDIO_LOGE("AAudio openStream failed: %s", AAudio_convertResultToText(r));
        g_stream = nullptr;
        return false;
    }

    r = AAudioStream_requestStart(g_stream);
    if (r != AAUDIO_OK) {
        AUDIO_LOGE("AAudio requestStart failed: %s", AAudio_convertResultToText(r));
        AAudioStream_close(g_stream);
        g_stream = nullptr;
        return false;
    }

    g_opened = true;
    AUDIO_LOGI("AAudio output opened: %d Hz, %d ch, burst=%d, low_latency=%d",
               AAudioStream_getSampleRate(g_stream), AAudioStream_getChannelCount(g_stream),
               AAudioStream_getFramesPerBurst(g_stream), int(g_low_latency.load()));
    return true;
}

uint32_t QueuedBuffers() {
    size_t avail = AvailableRead();
    return uint32_t(avail / kFrameBlock);
}

void Submit(const float* samples, uint32_t frames) {
    if (!samples || frames == 0) return;
    if (!g_opened) OpenOutput();
    float vol = g_master_volume.load(std::memory_order_relaxed);
    size_t space = AvailableWrite();
    uint32_t n = std::min(frames, uint32_t(space));
    // Standard ITU-R BS.775 5.1 -> Stereo downmix (FL, FR, C, LFE, BL, BR)
    for (uint32_t i = 0; i < n; ++i) {
        const float* f = samples + i * kChannels;
        float c_lfe = 0.7071f * f[2] + 0.35f * f[3];
        float l = f[0] + c_lfe + 0.7071f * f[4];
        float r = f[1] + c_lfe + 0.7071f * f[5];
        PushStereoFrame(l, r, vol);
    }
}

void SubmitStereo(const float* samples, uint32_t frames) {
    if (!samples || frames == 0) return;
    if (!g_opened) OpenOutput();
    float vol = g_master_volume.load(std::memory_order_relaxed);
    size_t space = AvailableWrite();
    uint32_t n = std::min(frames, uint32_t(space));
    for (uint32_t i = 0; i < n; ++i) {
        PushStereoFrame(samples[i * 2], samples[i * 2 + 1], vol);
    }
}

void SetOutputMode(uint32_t mode) {
    g_output_mode.store(mode, std::memory_order_relaxed);
}

void SetPaused(bool paused) {
    g_paused.store(paused, std::memory_order_relaxed);
    if (!g_stream) return;
    if (paused) AAudioStream_requestPause(g_stream);
    else AAudioStream_requestStart(g_stream);
}

std::unique_ptr<Reverb> MakeReverb(uint32_t in, uint32_t out, uint32_t /*frames*/) {
    if (in == 0 || out == 0) return nullptr;
    return std::make_unique<SimpleReverb>(in, out);
}

}  // namespace audio
