// Full Android implementation of the SDK app:: layer, wired to Launcher settings,
// GameActivity ANativeWindow, and Android storage directories.
#include "android_perf.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "app/app.h"
#include "core/log.h"

namespace android_platform {
std::string DataDir();
void* NativeWindow();
uint32_t SurfaceWidth();
uint32_t SurfaceHeight();
}  // namespace android_platform

namespace app {

namespace {
Settings g_settings;
std::mutex g_settings_lock;
std::atomic<uint32_t> g_boot_lang{kEnglish};
std::atomic<bool> g_paused{false};
}  // namespace

Settings& Get() { return g_settings; }

Renderer DefaultRenderer() { return Renderer::Vulkan; }

void Load() {
    std::lock_guard<std::mutex> lock(g_settings_lock);
    g_settings.renderer = Renderer::Vulkan;
    g_settings.display_mode = DisplayMode::Fullscreen;
    // Let android_perf::PaceFrame() pace frames cleanly instead of double-stalling on FIFO VSync
    g_settings.vsync = false;
    g_settings.async_shaders = true;
    g_settings.custom_textures = false;
    g_settings.dump_textures = false;
    g_settings.pause_on_focus_loss = true;
    g_settings.achievement_popup = false;
    g_boot_lang.store(ResolveLanguage(g_settings.language));
}

void Save() {}

void LogSettings() {
    LOGR("app: renderer=Vulkan render_percent=%u fps_cap=%u vsync=%d msaa=%u aniso=%u audio=%u",
         g_settings.render_percent, g_settings.fps_cap, int(g_settings.vsync),
         g_settings.msaa, g_settings.aniso, g_settings.audio_output);
}

void LogSystem() {
    LOGR("app: Android ARM64 surface=%ux%u data='%s'",
         android_platform::SurfaceWidth(), android_platform::SurfaceHeight(),
         android_platform::DataDir().c_str());
}

void ApplyDisplay() {}

Mode Desktop() {
    uint32_t w = android_platform::SurfaceWidth();
    uint32_t h = android_platform::SurfaceHeight();
    if (!w || !h) { w = 1280; h = 720; }
    return {w, h};
}

Mode Output() { return Desktop(); }
Mode CachedOutput() { return Desktop(); }

std::vector<Monitor> Monitors() {
    Mode m = Desktop();
    return {{1, m.width, m.height, true}};
}

int MonitorIndex(const std::vector<Monitor>&) { return 0; }

std::string MonitorName(const Monitor& m) {
    return std::to_string(m.number) + ": " + std::to_string(m.width) + "x" + std::to_string(m.height) + " (Android)";
}

void* GameMonitor() { return nullptr; }

std::vector<Mode> Resolutions() { return {Desktop(), {1280, 720}}; }

float RenderScale(uint32_t /*guest_height*/) {
    // Scale directly relative to Xbox 360 native 1280x720 rather than phone panel height
    // (1080p/1440p panels would otherwise silently render 1.5x-2.0x more pixels than Xbox 360).
    const auto& cfg = android_perf::Config();
    float pct = cfg.drs_enabled
                    ? android_perf::CurrentRenderScalePercent()
                    : float(g_settings.render_percent);
    return std::clamp(pct / 100.0f, 0.35f, 1.0f);
}

uint32_t ResolveLanguage(uint32_t setting) {
    if (setting != 0) return setting;
    return kEnglish;
}

uint32_t BootLanguage() { return g_boot_lang.load(); }

bool Widescreen() {
    Mode m = Output();
    return m.height > 0 && float(m.width) / float(m.height) >= 1.5f;
}

float DisplayAspect() {
    if (kGame.display_aspect) {
        if (float a = kGame.display_aspect(); a > 0.0f) return a;
    }
    Mode m = Output();
    return m.height > 0 ? float(m.width) / float(m.height) : 16.0f / 9.0f;
}

std::filesystem::path ExeDir() {
    std::string d = android_platform::DataDir();
    return d.empty() ? std::filesystem::current_path() : std::filesystem::path(d);
}

bool FindGame(GameFiles&) { return false; }

std::string Sha1(const std::vector<uint8_t>&) { return {}; }

bool PrepareGameCode(const GameFiles&) { return false; }
void PrepareShaders(const GameFiles&) {}
int Choose(const wchar_t*, const std::vector<std::wstring>&) { return -1; }
int Instance() { return 0; }

void* Window() { return android_platform::NativeWindow(); }

bool OpenSplash() { return false; }
void SplashFirstFrame() {}
void CloseSplash() {}
void OpenGameWindow(bool) {}

[[noreturn]] void HandOver(const std::filesystem::path&) {
    std::_Exit(0);
}

void HoldHandedFrame() {}
bool HandingOver() { return false; }
void HandoverSwap() {}

std::recursive_mutex& UiLock() {
    static std::recursive_mutex m;
    return m;
}

void PrepareUiAtlas() {}
void DrawAchievementPopup() {}

void Pace() {
    android_perf::PaceFrame();
}

void WaitWhileUnfocused() {
    while (g_paused.load(std::memory_order_acquire)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }
}

}  // namespace app
