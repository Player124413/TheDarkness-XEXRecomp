// Bridges SDK interfaces (optional audio XMA/WMA fallback, xam/voice, game/menu,
// WIC-free screenshot/texturedumper, gpu::CreateRenderer -> real VulkanBackend)
// to Android native implementations.
#include <memory>

#include "android_perf.h"
#include "audio/wma_decoder.h"
#include "audio/xma_decoder.h"
#include "core/log.h"
#include "game/menu.h"
#include "gpu/backend.h"
#include "gpu/screenshot.h"
#include "gpu/texturedumper.h"
#include "kernel/kernel.h"
#include "xam/xam.h"

namespace kernel {
void android_perf_pin_guest(uint8_t core) {
    android_perf::PinGuestThread(core);
}
}  // namespace kernel

#ifndef HAS_ANDROID_FFMPEG
// Fallback silence decoders when building locally without ARM64 FFmpeg (CI builds with real FFmpeg!)
namespace audio {

struct XmaDecoder::Impl {
    uint32_t channels = 2;
};

XmaDecoder::XmaDecoder(uint32_t /*rate*/, uint32_t channels) : impl_(std::make_unique<Impl>()) {
    impl_->channels = channels ? channels : 2;
}
XmaDecoder::~XmaDecoder() = default;
void XmaDecoder::Packet(const uint8_t* /*packet*/, std::vector<int16_t>& pcm) {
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
#endif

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

// Desktop WIC screenshot & texture pack dumper are no-ops on Android (no wincodec.h).
void SaveScreenshot(uint32_t, uint32_t, const uint8_t*, size_t) {}

namespace texturedumper {
bool Update() { return false; }
uint32_t Generation() { return 0; }
bool Replacing() { return false; }
bool Covers(const xenos::TextureFetch&, DXGI_FORMAT) { return false; }
uint64_t Key(const xenos::TextureFetch&, const Level&) { return 0; }
bool WantsDump(uint64_t) { return false; }
void Dump(uint64_t, Image) {}
Lookup Take(uint64_t, Image&) { return Lookup::None; }
}  // namespace texturedumper

// Route ALL renderer creation to the real VulkanBackend in sdk/runtime/gpu/vulkan.cpp!
std::unique_ptr<Backend> CreateBackend() { return CreateVulkanBackend(); }
std::unique_ptr<Backend> CreateD3D11Backend() { return CreateVulkanBackend(); }
app::Renderer Renderer(app::Renderer) { return app::Renderer::Vulkan; }
bool Supported(app::Renderer r) { return r == app::Renderer::Vulkan; }
void LogSupport() { LOGR("gpu(android): real VulkanBackend enabled"); }
std::unique_ptr<Backend> CreateRenderer(app::Renderer) { return CreateVulkanBackend(); }
void NoRenderer() {
    LOGE("gpu(android): no Vulkan renderer available");
    kernel::Shutdown(1);
}

}  // namespace gpu
