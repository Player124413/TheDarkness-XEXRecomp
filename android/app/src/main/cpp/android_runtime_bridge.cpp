// Bridges SDK interfaces (audio XMA/WMA decoder fallback, xam/voice, game/menu, gpu::CreateRenderer)
// to Android native implementations.
#include <memory>

#include "android_perf.h"
#include "audio/wma_decoder.h"
#include "audio/xma_decoder.h"
#include "core/log.h"
#include "game/menu.h"
#include "gpu/backend.h"
#include "kernel/kernel.h"
#include "xam/xam.h"

void android_perf_pin_guest(uint8_t core) {
    android_perf::PinGuestThread(core);
}

namespace audio {

struct XmaDecoder::Impl {
    uint32_t channels = 2;
};

XmaDecoder::XmaDecoder(uint32_t /*rate*/, uint32_t channels) : impl_(std::make_unique<Impl>()) {
    impl_->channels = channels ? channels : 2;
}
XmaDecoder::~XmaDecoder() = default;
void XmaDecoder::Packet(const uint8_t* /*packet*/, std::vector<int16_t>& pcm) {
    // Outputs silence until ARM64 FFmpeg (libavcodec/libavutil) is bundled in Milestone 3.
    pcm.insert(pcm.end(), 512u * impl_->channels, 0);
}
void XmaDecoder::Jump() {}

struct WmaDecoder::Impl {
    uint32_t channels = 2;
};

WmaDecoder::WmaDecoder(const Format& format) : impl_(std::make_unique<Impl>()) {
    impl_->channels = format.channels ? format.channels : 2;
}
WmaDecoder::~WmaDecoder() = default;
void WmaDecoder::Packet(const uint8_t* /*packet*/, std::vector<int16_t>& /*pcm*/) {}
void WmaDecoder::Jump() {}

}  // namespace audio

namespace xam {
// Voice headset recording is optional on Android (no SDL3 audio capture dependency).
void RegisterVoice() {}
// Background Media Foundation music player (XMP) is replaced by stub on Android.
bool MusicMessage(uint32_t, uint32_t, uint32_t& result) {
    result = 0;
    return false;
}
}  // namespace xam

namespace menu {
// Desktop ImGui F10 menu is replaced by native Android Launcher + touch overlay controls.
bool Message(void*, uint32_t, uintptr_t, intptr_t, intptr_t*) { return false; }
void Ui(double) {}
void Pad(int, input::Pad&) {}
}  // namespace menu

namespace gpu {
namespace {

// Temporary Android Backend adapter while full sdk/runtime/gpu/vulkan.cpp + SPIR-V shader
// pipeline is wired up in Milestone 2. Allows the full Xbox 360 CPU/kernel/XAM/XDK runtime
// and libdarkness_code.so to boot, execute title logic, initialize XAudio2/AAudio, and count frames.
class AndroidBringupBackend final : public Backend {
public:
    bool Init(uint32_t w, uint32_t h) override {
        LOGR("gpu(android): initialized bringup backend (%ux%u)", w, h);
        return true;
    }
    void Draw(const State&, const DrawArgs&) override {}
    void Clear(const State&, uint32_t, const float*, float, uint32_t, const Rect*) override {}
    void Resolve(const State&, const ResolveArgs&) override {}
    void Present(const uint32_t*) override {
        if (frames_++ == 0) LOGR("gpu(android): first guest Present() received!");
    }
    void BeginQuery(uint32_t) override {}
    void EndQuery(uint32_t) override {}
    bool QueryResult(uint32_t, uint32_t& samples) override {
        samples = 0;
        return true;
    }

private:
    uint64_t frames_ = 0;
};

}  // namespace

std::unique_ptr<Backend> CreateBackend() { return std::make_unique<AndroidBringupBackend>(); }
std::unique_ptr<Backend> CreateD3D11Backend() { return std::make_unique<AndroidBringupBackend>(); }
std::unique_ptr<Backend> CreateVulkanBackend() { return std::make_unique<AndroidBringupBackend>(); }
app::Renderer Renderer(app::Renderer) { return app::Renderer::Vulkan; }
bool Supported(app::Renderer r) { return r == app::Renderer::Vulkan; }
void LogSupport() { LOGR("gpu(android): Vulkan backend selected"); }
std::unique_ptr<Backend> CreateRenderer(app::Renderer) { return CreateVulkanBackend(); }
void NoRenderer() {
    LOGE("gpu(android): no renderer available");
    kernel::Shutdown(1);
}

}  // namespace gpu
