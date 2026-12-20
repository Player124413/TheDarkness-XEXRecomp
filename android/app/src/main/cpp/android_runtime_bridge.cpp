// Bridges SDK interfaces (audio/libav, audio/xaudio2, xam/voice, game/menu, gpu::CreateRenderer)
// to Android native implementations.
#include <dlfcn.h>

#include <memory>
#include <mutex>
#include <string>

#include "android_perf.h"
#include "audio/libav.h"
#include "audio/xaudio2.h"
#include "core/log.h"
#include "game/menu.h"
#include "gpu/backend.h"
#include "kernel/kernel.h"
#include "xam/xam.h"

void android_perf_pin_guest(uint8_t core) {
    android_perf::PinGuestThread(core);
}

namespace audio {

#define AV_LOAD_OPT(lib, f) ok = (f = reinterpret_cast<decltype(f)>(dlsym(lib, #f))) && ok

bool Av::Load() {
    void* codec = dlopen("libavcodec.so", RTLD_NOW);
    void* util = dlopen("libavutil.so", RTLD_NOW);
    if (!codec || !util) return false;
    bool ok = true;
    AV_LOAD_OPT(codec, avcodec_find_decoder);
    AV_LOAD_OPT(codec, avcodec_alloc_context3);
    AV_LOAD_OPT(codec, avcodec_open2);
    AV_LOAD_OPT(codec, avcodec_free_context);
    AV_LOAD_OPT(codec, avcodec_send_packet);
    AV_LOAD_OPT(codec, avcodec_receive_frame);
    AV_LOAD_OPT(codec, avcodec_flush_buffers);
    AV_LOAD_OPT(codec, av_packet_alloc);
    AV_LOAD_OPT(codec, av_packet_free);
    AV_LOAD_OPT(codec, av_new_packet);
    AV_LOAD_OPT(codec, av_packet_unref);
    AV_LOAD_OPT(util, av_frame_alloc);
    AV_LOAD_OPT(util, av_frame_free);
    AV_LOAD_OPT(util, av_channel_layout_default);
    AV_LOAD_OPT(util, av_mallocz);
    return ok;
}

const Av* Libav() {
    static Av av;
    static bool loaded = false;
    static std::once_flag once;
    std::call_once(once, [] {
        loaded = av.Load();
        if (!loaded) {
            LOGR("audio: optional libavcodec.so/libavutil.so not bundled; XMA/WMA will output silence until FFmpeg ARM64 is added");
        }
    });
    return loaded ? &av : nullptr;
}

}  // namespace audio

namespace xam {
// Voice headset recording is optional on Android (no SDL3 audio capture dependency).
void RegisterVoice() {}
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
