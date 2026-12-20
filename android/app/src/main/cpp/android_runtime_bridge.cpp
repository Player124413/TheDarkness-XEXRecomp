// Bridges SDK interfaces (audio XMA/WMA decoder fallback, xam/voice, game/menu, gpu::CreateRenderer)
// to Android native implementations.
#include <memory>

#include "android_perf.h"
#include "audio/wma_decoder.h"
#include "audio/xma_decoder.h"
#include "core/log.h"
#include "game/menu.h"
#include "gpu/backend.h"
#include "gpu/compiler.h"
#include "kernel/kernel.h"
#include "xam/xam.h"

#include <chrono>
#include <filesystem>
#include <thread>

namespace kernel {
void android_perf_pin_guest(uint8_t core) {
    android_perf::PinGuestThread(core);
}
}  // namespace kernel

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
void ListUserPlaylists(Enumerator&, uint32_t) {}
}  // namespace xam

namespace menu {
// Desktop ImGui F10 menu is replaced by native Android Launcher + touch overlay controls.
bool Message(void*, uint32_t, uintptr_t, intptr_t, intptr_t*) { return false; }
void Ui(double) {}
void Pad(int, input::Pad&) {}
bool Open() { return false; }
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

// Shader cache / worker-pool bridge (gpu/compiler.h).
// Milestone 2 wires up full SPIR-V compilation + share/shaders_spirv.bin lookup for vulkan.cpp.
uint64_t Hash64(const void* data, size_t n, uint64_t seed) {
    const uint8_t* p = static_cast<const uint8_t*>(data);
    uint64_t h = seed ? seed : 0xCBF29CE484222325ull;
    for (size_t i = 0; i < n; ++i) {
        h ^= p[i];
        h *= 0x100000001B3ull;
    }
    return h;
}

std::filesystem::path ShareDir() {
    std::filesystem::path dir = app::ExeDir() / "share";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return dir;
}

uint64_t ShaderCacheBytes(ShaderTarget) { return 0; }
bool FindHlsl(const std::string&, const wchar_t*, std::vector<uint8_t>&, ShaderTarget) { return false; }
bool CompileHlsl(const std::string&, const wchar_t*, std::vector<uint8_t>&, ShaderTarget) { return false; }
HlslKey KeyHlsl(const std::string& hlsl, const wchar_t*) {
    return {Hash64(hlsl.data(), hlsl.size(), 1), Hash64(hlsl.data(), hlsl.size(), 2)};
}
bool FindDxil(const HlslKey&, std::vector<uint8_t>&, ShaderTarget) { return false; }
void Post(std::function<void()> job, bool) {
    if (job) std::thread(std::move(job)).detach();
}
void PostIdle(std::function<void()> job) {
    if (job) std::thread(std::move(job)).detach();
}
void Want(Wanted& wanted) {
    auto now = std::chrono::steady_clock::now().time_since_epoch().count();
    wanted.store(uint64_t(now), std::memory_order_relaxed);
}
void PostShader(std::function<void()> job, const Wanted&, bool) {
    if (job) std::thread(std::move(job)).detach();
}
void BoostBuilds(uint32_t) {}

}  // namespace gpu
