#include "android_perf.h"

#include <android/log.h>
#include <dlfcn.h>
#include <pthread.h>
#include <sched.h>
#include <sys/sysinfo.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>
#include <numeric>
#include <sstream>
#include <thread>

#define PERF_LOGI(...) __android_log_print(ANDROID_LOG_INFO, "DarknessPerf", __VA_ARGS__)
#define PERF_LOGW(...) __android_log_print(ANDROID_LOG_WARN, "DarknessPerf", __VA_ARGS__)

namespace android_perf {

namespace {

// Minimal dynamic ABI declarations for Android 12+ ADPF (APerformanceHintManager)
struct APerformanceHintManager;
struct APerformanceHintSession;
using PFN_getManager = APerformanceHintManager* (*)();
using PFN_createSession = APerformanceHintSession* (*)(APerformanceHintManager*, const int32_t*, size_t, int64_t);
using PFN_reportWork = int (*)(APerformanceHintSession*, int64_t);
using PFN_updateTarget = int (*)(APerformanceHintSession*, int64_t);
using PFN_closeSession = void (*)(APerformanceHintSession*);

struct AdpfApi {
    bool loaded = false;
    PFN_getManager get_manager = nullptr;
    PFN_createSession create_session = nullptr;
    PFN_reportWork report_work = nullptr;
    PFN_updateTarget update_target = nullptr;
    PFN_closeSession close_session = nullptr;
    APerformanceHintManager* manager = nullptr;
    APerformanceHintSession* session = nullptr;
    std::vector<int32_t> tids;
};

constexpr size_t kFrameHistory = 120;

std::mutex g_lock;
CpuTopology g_topo;
PerfConfig g_cfg;
AdpfApi g_adpf;
DeviceTier g_tier = DeviceTier::Performance;

std::string g_gpu_name = "Unknown Vulkan GPU";
uint32_t g_vk_api = 0;
bool g_has_bc = false;
bool g_has_push_desc = false;

std::atomic<int> g_thermal{0};
std::atomic<float> g_render_pct{85.0f};
std::atomic<uint64_t> g_total_frames{0};
std::atomic<int> g_ram_total_mb{0};

std::array<float, kFrameHistory> g_frame_ms{};
size_t g_frame_idx = 0;
size_t g_frame_count = 0;

uint64_t g_frame_start_ns = 0;
uint64_t g_next_present_ns = 0;

// PID-like DRS accumulator
float g_drs_ema_ms = 16.66f;
int g_drs_cooldown = 0;
int g_drs_over_budget_streak = 0;
int g_drs_under_budget_streak = 0;

inline uint64_t NowNs() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return uint64_t(ts.tv_sec) * 1000000000ull + uint64_t(ts.tv_nsec);
}

uint64_t ReadSysUint(const std::string& path) {
    std::ifstream f(path);
    uint64_t v = 0;
    if (f.is_open()) f >> v;
    return v;
}

std::string ReadProcValue(const char* path, const char* key) {
    std::ifstream f(path);
    std::string line;
    const size_t klen = std::strlen(key);
    while (std::getline(f, line)) {
        if (line.compare(0, klen, key) == 0) {
            size_t colon = line.find(':');
            if (colon != std::string::npos) {
                std::string val = line.substr(colon + 1);
                val.erase(0, val.find_first_not_of(" \t\r\n"));
                size_t end = val.find_last_not_of(" \t\r\n");
                if (end != std::string::npos) val.erase(end + 1);
                return val;
            }
        }
    }
    return {};
}

int ReadRamTotalMb() {
    struct sysinfo si{};
    if (sysinfo(&si) == 0) {
        return int((uint64_t(si.totalram) * uint64_t(si.mem_unit)) >> 20);
    }
    return 4096;
}

int ReadRamUsedMb() {
    std::ifstream f("/proc/self/statm");
    long total = 0, resident = 0;
    if (f >> total >> resident) {
        long page_size = sysconf(_SC_PAGESIZE);
        return int((uint64_t(resident) * uint64_t(page_size)) >> 20);
    }
    return 0;
}

void DiscoverTopology() {
    g_topo = {};
    g_topo.total_cores = std::max(1, int(sysconf(_SC_NPROCESSORS_CONF)));
    g_topo.soc_name = ReadProcValue("/proc/cpuinfo", "Hardware");
    if (g_topo.soc_name.empty()) {
        g_topo.soc_name = "ARM64 " + std::to_string(g_topo.total_cores) + "-core";
    }

    struct CoreScore {
        int id;
        uint64_t score;
        uint64_t freq;
    };
    std::vector<CoreScore> cores;
    cores.reserve(size_t(g_topo.total_cores));
    uint64_t max_score = 0, min_score = UINT64_MAX;

    for (int i = 0; i < g_topo.total_cores; ++i) {
        std::string base = "/sys/devices/system/cpu/cpu" + std::to_string(i);
        uint64_t cap = ReadSysUint(base + "/cpu_capacity");
        uint64_t freq = ReadSysUint(base + "/cpufreq/cpuinfo_max_freq");
        if (freq > g_topo.max_freq_khz) g_topo.max_freq_khz = freq;
        uint64_t score = cap > 0 ? cap : (freq > 0 ? freq : 1);
        max_score = std::max(max_score, score);
        min_score = std::min(min_score, score);
        cores.push_back({i, score, freq});
    }

    // Partition into big (prime+performance) vs little (efficiency) cores
    if (max_score > min_score) {
        uint64_t threshold = min_score + (max_score - min_score) / 3;
        for (const auto& c : cores) {
            if (c.score >= threshold) g_topo.big_cores.push_back(c.id);
            else g_topo.little_cores.push_back(c.id);
        }
    } else {
        // Homogeneous cluster: treat upper half as "big" logically
        int split = std::max(1, g_topo.total_cores / 2);
        for (int i = 0; i < g_topo.total_cores; ++i) {
            if (i >= split) g_topo.big_cores.push_back(i);
            else g_topo.little_cores.push_back(i);
        }
    }

    // Fallback safety: never leave big_cores empty
    if (g_topo.big_cores.empty()) {
        g_topo.big_cores.push_back(g_topo.total_cores - 1);
    }

    PERF_LOGI("CPU topology: %d cores (%zu big, %zu little), max freq %.2f GHz, SoC='%s'",
              g_topo.total_cores, g_topo.big_cores.size(), g_topo.little_cores.size(),
              double(g_topo.max_freq_khz) / 1e6, g_topo.soc_name.c_str());
}

void RecomputeTier() {
    int ram_mb = g_ram_total_mb.load();
    uint64_t freq_ghz_x10 = g_topo.max_freq_khz / 100000;
    if (ram_mb <= 4200 || g_topo.total_cores <= 4 || freq_ghz_x10 < 19) {
        g_tier = DeviceTier::Potato60;
    } else if (ram_mb >= 10000 && freq_ghz_x10 >= 29 && g_topo.big_cores.size() >= 3) {
        g_tier = DeviceTier::Ultra;
    } else if (ram_mb >= 6500 && freq_ghz_x10 >= 24) {
        g_tier = DeviceTier::Balanced;
    } else {
        g_tier = DeviceTier::Performance;
    }
}

void LoadAdpf() {
    if (g_adpf.loaded) return;
    g_adpf.loaded = true;
    void* lib = dlopen("libandroid.so", RTLD_NOW | RTLD_LOCAL);
    if (!lib) return;
    g_adpf.get_manager = reinterpret_cast<PFN_getManager>(dlsym(lib, "APerformanceHint_getManager"));
    g_adpf.create_session = reinterpret_cast<PFN_createSession>(dlsym(lib, "APerformanceHint_createSession"));
    g_adpf.report_work = reinterpret_cast<PFN_reportWork>(dlsym(lib, "APerformanceHint_reportActualWorkDuration"));
    g_adpf.update_target = reinterpret_cast<PFN_updateTarget>(dlsym(lib, "APerformanceHint_updateTargetWorkDuration"));
    g_adpf.close_session = reinterpret_cast<PFN_closeSession>(dlsym(lib, "APerformanceHint_closeSession"));
    if (g_adpf.get_manager && g_adpf.create_session && g_adpf.report_work) {
        g_adpf.manager = g_adpf.get_manager();
        PERF_LOGI("ADPF APerformanceHintManager %s", g_adpf.manager ? "available" : "unavailable on this OS");
    }
}

void RebuildAdpfSessionLocked() {
    if (!g_adpf.manager || !g_cfg.adpf_enabled || g_adpf.tids.empty()) {
        if (g_adpf.session && g_adpf.close_session) {
            g_adpf.close_session(g_adpf.session);
            g_adpf.session = nullptr;
        }
        return;
    }
    int64_t target_ns = g_cfg.target_fps > 0 ? (1000000000ll / g_cfg.target_fps) : 16666667ll;
    if (g_adpf.session && g_adpf.close_session) {
        g_adpf.close_session(g_adpf.session);
        g_adpf.session = nullptr;
    }
    g_adpf.session = g_adpf.create_session(g_adpf.manager, g_adpf.tids.data(), g_adpf.tids.size(), target_ns);
    PERF_LOGI("ADPF session %s (%zu threads, target %.2f ms)",
              g_adpf.session ? "started" : "failed", g_adpf.tids.size(), double(target_ns) / 1e6);
}

void ApplyAffinity(const std::vector<int>& cores) {
    if (!g_cfg.big_little_pin || cores.empty()) return;
    cpu_set_t set;
    CPU_ZERO(&set);
    for (int c : cores) {
        if (c >= 0 && c < CPU_SETSIZE) CPU_SET(c, &set);
    }
    sched_setaffinity(0, sizeof(set), &set);
}

std::string JsonEscape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        if (c == '"' || c == '\\') { out.push_back('\\'); out.push_back(c); }
        else if (c == '\n') out += "\\n";
        else if (uint8_t(c) >= 0x20) out.push_back(c);
    }
    return out;
}

}  // namespace

void Init() {
    std::lock_guard<std::mutex> lock(g_lock);
    g_ram_total_mb.store(ReadRamTotalMb());
    DiscoverTopology();
    RecomputeTier();
    LoadAdpf();

    // Auto-select default config from detected hardware tier
    switch (g_tier) {
        case DeviceTier::Ultra:
            g_cfg.base_render_percent = 100;
            g_cfg.drs_min_percent = 70;
            g_cfg.half_res_textures = false;
            break;
        case DeviceTier::Balanced:
            g_cfg.base_render_percent = 85;
            g_cfg.drs_min_percent = 60;
            g_cfg.half_res_textures = false;
            break;
        case DeviceTier::Performance:
            g_cfg.base_render_percent = 75;
            g_cfg.drs_min_percent = 50;
            g_cfg.half_res_textures = false;
            break;
        case DeviceTier::Potato60:
            g_cfg.base_render_percent = 60;
            g_cfg.drs_min_percent = 40;
            g_cfg.half_res_textures = true;
            break;
    }
    g_render_pct.store(float(g_cfg.base_render_percent));
    PERF_LOGI("Detected tier %d (RAM=%d MB), initial scale=%.0f%%, half_res_tex=%d",
              int(g_tier), g_ram_total_mb.load(), g_render_pct.load(), int(g_cfg.half_res_textures));
}

void Shutdown() {
    std::lock_guard<std::mutex> lock(g_lock);
    if (g_adpf.session && g_adpf.close_session) {
        g_adpf.close_session(g_adpf.session);
        g_adpf.session = nullptr;
    }
    g_adpf.tids.clear();
}

const CpuTopology& Topology() { return g_topo; }
DeviceTier DetectedTier() { return g_tier; }

void SetGpuInfo(const std::string& gpu_name, uint32_t vulkan_api_version, bool has_bc, bool has_push_desc) {
    std::lock_guard<std::mutex> lock(g_lock);
    g_gpu_name = gpu_name;
    g_vk_api = vulkan_api_version;
    g_has_bc = has_bc;
    g_has_push_desc = has_push_desc;
    PERF_LOGI("GPU info: '%s', Vulkan %u.%u, HW BC=%d, push_desc=%d",
              gpu_name.c_str(), (vulkan_api_version >> 22) & 0x7Fu, (vulkan_api_version >> 12) & 0x3FFu,
              int(has_bc), int(has_push_desc));
}

void ApplyConfig(const PerfConfig& cfg) {
    std::lock_guard<std::mutex> lock(g_lock);
    bool adpf_changed = (cfg.adpf_enabled != g_cfg.adpf_enabled) || (cfg.target_fps != g_cfg.target_fps);
    g_cfg = cfg;
    g_cfg.drs_min_percent = std::clamp(g_cfg.drs_min_percent, 40, 100);
    g_cfg.drs_max_percent = std::clamp(g_cfg.drs_max_percent, g_cfg.drs_min_percent, 100);
    g_cfg.base_render_percent = std::clamp(g_cfg.base_render_percent, 40, 100);
    // Always apply user's chosen render scale immediately (including when DRS is enabled)
    g_render_pct.store(float(g_cfg.base_render_percent));
    g_drs_over_budget_streak = 0;
    g_drs_under_budget_streak = 0;
    g_drs_cooldown = 30;
    PERF_LOGI("Perf config: fps=%d drs=%d(%d..%d) scale=%d%% pin=%d adpf=%d thermal=%d halfTex=%d async=%d",
              g_cfg.target_fps, int(g_cfg.drs_enabled), g_cfg.drs_min_percent, g_cfg.drs_max_percent,
              g_cfg.base_render_percent, int(g_cfg.big_little_pin), int(g_cfg.adpf_enabled),
              int(g_cfg.thermal_guard), int(g_cfg.half_res_textures), int(g_cfg.async_shaders));
    if (adpf_changed) {
        RebuildAdpfSessionLocked();
    }
}

const PerfConfig& Config() { return g_cfg; }

void PinRenderThread() {
    ApplyAffinity(g_topo.big_cores);
    RegisterAdpfThread(int32_t(gettid()));
}

void PinGuestThread(int guest_processor) {
    if (!g_cfg.big_little_pin || g_topo.big_cores.empty()) return;
    // Place main guest thread (0) and audio/render (1) on big cores; spread background workers
    if (guest_processor <= 2) {
        ApplyAffinity(g_topo.big_cores);
        if (guest_processor == 0) RegisterAdpfThread(int32_t(gettid()));
    } else if (!g_topo.little_cores.empty()) {
        ApplyAffinity(g_topo.little_cores);
    }
}

void PinWorkerThread() {
    if (!g_topo.little_cores.empty()) {
        ApplyAffinity(g_topo.little_cores);
    }
}

void RegisterAdpfThread(int32_t tid) {
    std::lock_guard<std::mutex> lock(g_lock);
    if (std::find(g_adpf.tids.begin(), g_adpf.tids.end(), tid) != g_adpf.tids.end()) return;
    if (g_adpf.tids.size() >= 8) return;
    g_adpf.tids.push_back(tid);
    RebuildAdpfSessionLocked();
}

void BeginFrame() {
    g_frame_start_ns = NowNs();
}

void EndFrame() {
    uint64_t now = NowNs();
    uint64_t work_ns = g_frame_start_ns ? (now - g_frame_start_ns) : 0;
    // Always advance start time cleanly on frame 1 so frame 2+ measures real present-to-present time
    if (work_ns == 0) {
        g_frame_start_ns = now;
        return;
    }
    float ms = float(double(work_ns) / 1e6);

    // Report actual work duration to Android ADPF scheduler so CPU/GPU boost preemptively
    if (g_adpf.session && g_adpf.report_work && work_ns > 0 && work_ns < 500000000ull) {
        g_adpf.report_work(g_adpf.session, int64_t(work_ns));
    }

    // Telemetry history (thread-safe for UI thread HUD reads)
    if (ms > 0.05f && ms < 10000.0f) {
        std::lock_guard<std::mutex> lock(g_lock);
        g_frame_ms[g_frame_idx] = ms;
        g_frame_idx = (g_frame_idx + 1) % kFrameHistory;
        if (g_frame_count < kFrameHistory) g_frame_count++;
    }
    g_total_frames.fetch_add(1, std::memory_order_relaxed);

    // Dynamic Resolution Scaling (DRS) + Thermal Guard
    // Quantized to 5% increments with conservative cooldown to avoid target recreation stutters.
    // Ignore severe one-shot stalls (> 120 ms) such as shader/pipeline compile spikes so resolution
    // doesn't collapse to 40% unnecessarily.
    if (g_cfg.drs_enabled && g_cfg.target_fps > 0 && ms > 0.1f && ms < 120.0f) {
        g_drs_ema_ms = g_drs_ema_ms * 0.85f + ms * 0.15f;
        const float budget_ms = 1000.0f / float(g_cfg.target_fps);

        int max_pct = std::min(g_cfg.drs_max_percent, g_cfg.base_render_percent);
        int thermal = g_thermal.load(std::memory_order_relaxed);
        if (g_cfg.thermal_guard) {
            if (thermal >= 4) max_pct = std::min(max_pct, 55);
            else if (thermal == 3) max_pct = std::min(max_pct, 65);
            else if (thermal == 2) max_pct = std::min(max_pct, 80);
        }

        if (g_drs_cooldown > 0) {
            g_drs_cooldown--;
        } else {
            float cur = g_render_pct.load(std::memory_order_relaxed);
            if (g_drs_ema_ms > budget_ms * 1.05f) {
                g_drs_over_budget_streak++;
                g_drs_under_budget_streak = 0;
                if (g_drs_over_budget_streak >= 15 && cur > float(g_cfg.drs_min_percent)) {
                    float step = g_drs_ema_ms > budget_ms * 1.5f ? 10.0f : 5.0f;
                    cur = std::max(float(g_cfg.drs_min_percent), cur - step);
                    g_render_pct.store(cur, std::memory_order_relaxed);
                    g_drs_cooldown = 45;
                    g_drs_over_budget_streak = 0;
                }
            } else if (g_drs_ema_ms < budget_ms * 0.65f) {
                g_drs_under_budget_streak++;
                g_drs_over_budget_streak = 0;
                if (g_drs_under_budget_streak >= 60 && cur < float(max_pct)) {
                    cur = std::min(float(max_pct), cur + 5.0f);
                    g_render_pct.store(cur, std::memory_order_relaxed);
                    g_drs_cooldown = 90;
                    g_drs_under_budget_streak = 0;
                }
            } else {
                g_drs_over_budget_streak = 0;
                g_drs_under_budget_streak = 0;
            }
            if (cur > float(max_pct)) {
                g_render_pct.store(float(max_pct), std::memory_order_relaxed);
            }
        }
    }
}

void PaceFrame() {
    if (g_cfg.target_fps <= 0) return;
    const uint64_t interval_ns = 1000000000ull / uint64_t(g_cfg.target_fps);
    uint64_t now = NowNs();
    if (g_next_present_ns == 0 || now > g_next_present_ns + interval_ns * 2) {
        g_next_present_ns = now + interval_ns;
        return;
    }
    if (now < g_next_present_ns) {
        uint64_t remaining = g_next_present_ns - now;
        // Sleep bulk (> 1.5 ms) then spin/yield for sub-millisecond frame pacing accuracy
        if (remaining > 1500000ull) {
            uint64_t sleep_ns = remaining - 1200000ull;
            timespec req{time_t(sleep_ns / 1000000000ull), long(sleep_ns % 1000000000ull)};
            nanosleep(&req, nullptr);
        }
        while (NowNs() < g_next_present_ns) {
#if defined(__aarch64__)
            __asm__ volatile("yield" ::: "memory");
#else
            std::this_thread::yield();
#endif
        }
    }
    g_next_present_ns += interval_ns;
}

float CurrentRenderScalePercent() {
    return g_render_pct.load(std::memory_order_relaxed);
}

void OnThermalStatusChanged(int status) {
    int prev = g_thermal.exchange(status, std::memory_order_relaxed);
    if (prev != status) {
        PERF_LOGW("Thermal status changed: %d -> %d", prev, status);
    }
}

void SetThermalGuardLevel(int status) {
    OnThermalStatusChanged(status);
}

void OnTrimMemory(int level) {
    PERF_LOGW("Memory trim requested (level=%d), RAM used=%d/%d MB",
              level, ReadRamUsedMb(), g_ram_total_mb.load());
}

Telemetry GetTelemetry() {
    Telemetry t;
    t.render_scale_pct = g_render_pct.load(std::memory_order_relaxed);
    t.thermal_status = g_thermal.load(std::memory_order_relaxed);
    t.ram_used_mb = ReadRamUsedMb();
    t.ram_total_mb = g_ram_total_mb.load();
    t.device_tier = int(g_tier);
    t.big_core_count = int(g_topo.big_cores.size());
    t.little_core_count = int(g_topo.little_cores.size());
    t.adpf_active = (g_adpf.session != nullptr);
    t.bc_hw_support = g_has_bc;
    t.total_frames = g_total_frames.load(std::memory_order_relaxed);

    std::vector<float> sorted;
    {
        std::lock_guard<std::mutex> lock(g_lock);
        if (g_frame_count > 0) {
            sorted.assign(g_frame_ms.begin(), g_frame_ms.begin() + g_frame_count);
        }
    }
    if (!sorted.empty()) {
        float sum = 0.0f;
        for (float v : sorted) sum += v;
        float avg = sum / float(sorted.size());
        std::sort(sorted.begin(), sorted.end());
        size_t p99_idx = std::min(sorted.size() - 1, (sorted.size() * 99) / 100);
        t.frame_time_ms = avg;
        t.frame_time_p99_ms = sorted[p99_idx];
        t.fps = avg > 0.01f ? std::min(240.0f, 1000.0f / avg) : 0.0f;
        t.fps_1pct_low = t.frame_time_p99_ms > 0.01f ? std::min(240.0f, 1000.0f / t.frame_time_p99_ms) : 0.0f;
    }
    return t;
}

std::string GetDiagnosticsJson() {
    std::lock_guard<std::mutex> lock(g_lock);
    uint32_t major = (g_vk_api >> 22) & 0x7Fu;
    uint32_t minor = (g_vk_api >> 12) & 0x3FFu;
    std::ostringstream os;
    os << "{"
       << "\"soc\":\"" << JsonEscape(g_topo.soc_name) << "\","
       << "\"gpu\":\"" << JsonEscape(g_gpu_name) << "\","
       << "\"vulkan\":\"" << major << "." << minor << "\","
       << "\"cores\":" << g_topo.total_cores << ","
       << "\"bigCores\":" << g_topo.big_cores.size() << ","
       << "\"littleCores\":" << g_topo.little_cores.size() << ","
       << "\"maxFreqGhz\":" << (double(g_topo.max_freq_khz) / 1e6) << ","
       << "\"ramTotalMb\":" << g_ram_total_mb.load() << ","
       << "\"ramUsedMb\":" << ReadRamUsedMb() << ","
       << "\"tier\":" << int(g_tier) << ","
       << "\"bcHw\":" << (g_has_bc ? "true" : "false") << ","
       << "\"pushDesc\":" << (g_has_push_desc ? "true" : "false") << ","
       << "\"adpf\":" << (g_adpf.manager ? "true" : "false") << ","
       << "\"thermal\":" << g_thermal.load()
       << "}";
    return os.str();
}

}  // namespace android_perf
