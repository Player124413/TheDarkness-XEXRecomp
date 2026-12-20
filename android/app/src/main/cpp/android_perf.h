#pragma once
// Android 64-bit Performance & Optimization Engine
//   - big.LITTLE / Prime core CPU topology discovery & thread pinning
//   - ADPF (Android Dynamic Performance Framework) hint session (API 31+, dynamic dlopen)
//   - Dynamic Resolution Scaling (DRS) PID controller targeting locked 60/90/120 FPS
//   - Thermal throttling protection (PowerManager thermal status 0..6)
//   - High-precision monotonic frame pacer
//   - Memory pressure trim hooks
//   - Real-time telemetry snapshot for HUD & launcher benchmark
#include <cstdint>
#include <string>
#include <vector>

namespace android_perf {

enum class DeviceTier : int {
    Potato60 = 0,     // Entry 64-bit (<4 GB RAM or weak GPU/SoC)
    Performance = 1,  // Mid-range 64-bit (Snapdragon 6xx/7xx, Helio G99, Mali-G57)
    Balanced = 2,     // Upper mid-range (Snapdragon 7+ Gen, Dimensity 8xxx)
    Ultra = 3,        // Flagship (Snapdragon 8 Gen 2/3/Elite, Dimensity 9xxx, Xclipse 940)
};

struct CpuTopology {
    int total_cores = 0;
    std::vector<int> big_cores;     // Prime + Performance cores
    std::vector<int> little_cores;  // Efficiency cores
    uint64_t max_freq_khz = 0;
    std::string soc_name;
};

struct PerfConfig {
    int target_fps = 60;          // 30, 60, 90, 120, 0 = uncapped
    bool drs_enabled = true;      // Dynamic resolution scaling for locked FPS
    int drs_min_percent = 50;     // 40..100
    int drs_max_percent = 100;    // 50..100
    int base_render_percent = 85; // User's static/initial render scale %
    bool big_little_pin = true;   // Pin render/main threads to big cores
    bool adpf_enabled = true;     // Android Dynamic Performance Framework hint session
    bool thermal_guard = true;    // Gracefully reduce resolution before thermal throttling hits
    bool half_res_textures = false; // Fast 2x2 decode for low-RAM devices
    bool async_shaders = true;    // Never stall frames for shader compilation
};

struct Telemetry {
    float fps = 0.0f;
    float fps_1pct_low = 0.0f;
    float frame_time_ms = 0.0f;
    float frame_time_p99_ms = 0.0f;
    float render_scale_pct = 100.0f;
    int thermal_status = 0;  // PowerManager.THERMAL_STATUS_* (0=NONE .. 6=SHUTDOWN)
    int ram_used_mb = 0;
    int ram_total_mb = 0;
    int device_tier = 1;
    int big_core_count = 0;
    int little_core_count = 0;
    bool adpf_active = false;
    bool bc_hw_support = false;
    uint64_t total_frames = 0;
};

void Init();
void Shutdown();

const CpuTopology& Topology();
DeviceTier DetectedTier();
void SetGpuInfo(const std::string& gpu_name, uint32_t vulkan_api_version, bool has_bc, bool has_push_desc);

void ApplyConfig(const PerfConfig& cfg);
const PerfConfig& Config();

// Thread placement & ADPF
void PinRenderThread();
void PinGuestThread(int guest_processor);
void PinWorkerThread();
void RegisterAdpfThread(int32_t tid);

// Frame loop hooks
void BeginFrame();
void EndFrame();
// High-precision sleep/yield to hold target FPS
void PaceFrame();
// Current recommended internal render scale percentage (40..100)
float CurrentRenderScalePercent();

// System events from Kotlin
void OnThermalStatusChanged(int status);
void OnTrimMemory(int level);
void SetThermalGuardLevel(int status);

// Telemetry snapshot for HUD & diagnostics
Telemetry GetTelemetry();
// JSON summary string of device capabilities & detected optimal profile
std::string GetDiagnosticsJson();

}  // namespace android_perf
