// Android Platform Layer:
//   - Logging redirected to Android Logcat + optional rotating file
//   - App settings persistence (settings.toml in app filesDir)
//   - ANativeWindow Vulkan surface bootstrap, capability probe, & live pacing loop
//   - Game assets verifier (default.xex / .iso / TU_* / libdarkness_code.so)
#include "android_perf.h"

#include <android/log.h>
#include <android/native_window.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <signal.h>
#include <ucontext.h>
#include <unistd.h>
#include <vulkan/vulkan.h>
#include <vulkan/vulkan_android.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "app/app.h"
#include "core/log.h"
#include "cpu/dispatch.h"
#include "gpu/vulkan_api.h"
#include "kernel/kernel.h"

namespace fs = std::filesystem;

namespace logx {

static std::mutex g_log_lock;
static FILE* g_log_file = nullptr;
static std::string g_log_path;
static std::string g_prev_log_path;
static std::string g_crash_path;
static char g_crash_path_raw[512] = {};
static char g_log_path_raw[512] = {};
static struct sigaction g_old_sa[32];

static void WriteStrFd(int fd, const char* s) {
    if (fd >= 0 && s) (void)::write(fd, s, std::strlen(s));
}

static void WriteHexFd(int fd, uintptr_t v) {
    char buf[20];
    buf[0] = '0';
    buf[1] = 'x';
    for (int i = 0; i < 16; ++i) {
        int nib = int((v >> ((15 - i) * 4)) & 0xFu);
        buf[2 + i] = char(nib < 10 ? ('0' + nib) : ('a' + (nib - 10)));
    }
    buf[18] = '\0';
    WriteStrFd(fd, buf);
}

static void DumpAddrFd(int fd, const char* label, uintptr_t addr) {
    WriteStrFd(fd, label);
    WriteHexFd(fd, addr);
    Dl_info info{};
    if (addr && dladdr(reinterpret_cast<void*>(addr), &info)) {
        if (info.dli_fname) {
            WriteStrFd(fd, " (");
            const char* slash = std::strrchr(info.dli_fname, '/');
            WriteStrFd(fd, slash ? slash + 1 : info.dli_fname);
            WriteStrFd(fd, "+");
            WriteHexFd(fd, addr - uintptr_t(info.dli_fbase));
            if (info.dli_sname) {
                WriteStrFd(fd, " ");
                WriteStrFd(fd, info.dli_sname);
                WriteStrFd(fd, "+");
                WriteHexFd(fd, addr - uintptr_t(info.dli_saddr));
            }
            WriteStrFd(fd, ")");
        }
    }
    WriteStrFd(fd, "\n");
}

static const char* SigName(int sig) {
    switch (sig) {
        case SIGSEGV: return "SIGSEGV";
        case SIGABRT: return "SIGABRT";
        case SIGBUS:  return "SIGBUS";
        case SIGILL:  return "SIGILL";
        case SIGFPE:  return "SIGFPE";
        case SIGTRAP: return "SIGTRAP";
        default:      return "SIGNAL";
    }
}

static void CrashSignalHandler(int sig, siginfo_t* si, void* uctx_void) {
    int fds[2];
    fds[0] = g_crash_path_raw[0] ? ::open(g_crash_path_raw, O_WRONLY | O_CREAT | O_TRUNC, 0644) : -1;
    fds[1] = g_log_path_raw[0] ? ::open(g_log_path_raw, O_WRONLY | O_CREAT | O_APPEND, 0644) : -1;

    for (int fd : fds) {
        if (fd < 0) continue;
        WriteStrFd(fd, "\n=== NATIVE CRASH ===\nSignal: ");
        WriteStrFd(fd, SigName(sig));
        WriteStrFd(fd, "\nFault addr: ");
        WriteHexFd(fd, si ? uintptr_t(si->si_addr) : 0);
        WriteStrFd(fd, "\n");
#if defined(__aarch64__)
        if (auto* uc = static_cast<ucontext_t*>(uctx_void)) {
            const auto& mc = uc->uc_mcontext;
            DumpAddrFd(fd, "PC: ", uintptr_t(mc.pc));
            DumpAddrFd(fd, "LR: ", uintptr_t(mc.regs[30]));
            WriteStrFd(fd, "SP: ");
            WriteHexFd(fd, uintptr_t(mc.sp));
            WriteStrFd(fd, "\nBacktrace (FP walk):\n");
            uintptr_t fp = uintptr_t(mc.regs[29]);
            for (int depth = 0; depth < 24 && fp && (fp & 7u) == 0; ++depth) {
                auto* frame = reinterpret_cast<uintptr_t*>(fp);
                uintptr_t next_fp = frame[0];
                uintptr_t ret_pc = frame[1];
                if (!ret_pc) break;
                DumpAddrFd(fd, "  #", ret_pc);
                if (next_fp <= fp || next_fp - fp > (1u << 22)) break;
                fp = next_fp;
            }
        }
#else
        (void)uctx_void;
#endif
        WriteStrFd(fd, "=== END NATIVE CRASH ===\n");
        ::fsync(fd);
        ::close(fd);
    }

    __android_log_print(ANDROID_LOG_FATAL, "TheDarkness", "NATIVE CRASH: %s fault=%p",
                        SigName(sig), si ? si->si_addr : nullptr);

    if (sig >= 0 && sig < 32 && g_old_sa[sig].sa_sigaction &&
        (g_old_sa[sig].sa_flags & SA_SIGINFO)) {
        g_old_sa[sig].sa_sigaction(sig, si, uctx_void);
    }
    signal(sig, SIG_DFL);
    raise(sig);
}

static void InstallCrashHandlers() {
    static bool installed = false;
    if (installed) return;
    installed = true;
    const int sigs[] = {SIGSEGV, SIGABRT, SIGBUS, SIGILL, SIGFPE, SIGTRAP};
    struct sigaction sa{};
    sa.sa_sigaction = CrashSignalHandler;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset(&sa.sa_mask);
    for (int s : sigs) {
        if (s >= 0 && s < 32) sigaction(s, &sa, &g_old_sa[s]);
    }
}

void Init(const std::string& dir, const std::string& prefix, bool append) {
    std::lock_guard<std::mutex> lock(g_log_lock);
    std::error_code ec;
    fs::create_directories(dir, ec);
    g_log_path = dir + "/" + prefix + ".log";
    g_prev_log_path = dir + "/" + prefix + ".prev.log";
    g_crash_path = dir + "/crash_last.txt";
    std::snprintf(g_crash_path_raw, sizeof(g_crash_path_raw), "%s", g_crash_path.c_str());
    std::snprintf(g_log_path_raw, sizeof(g_log_path_raw), "%s", g_log_path.c_str());

    if (g_log_file) {
        std::fclose(g_log_file);
        g_log_file = nullptr;
    }
    // Rotate previous session log so reopening the launcher after a crash preserves it!
    if (!append && fs::exists(g_log_path, ec) && fs::file_size(g_log_path, ec) > 0) {
        fs::remove(g_prev_log_path, ec);
        fs::rename(g_log_path, g_prev_log_path, ec);
    }
    g_log_file = std::fopen(g_log_path.c_str(), append ? "a" : "w");
    InstallCrashHandlers();
}

void Write(Level lv, const char* fmt, ...) {
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);

    int prio = ANDROID_LOG_INFO;
    const char* tag_lv = "I";
    switch (lv) {
        case Level::Debug: prio = ANDROID_LOG_DEBUG; tag_lv = "D"; break;
        case Level::Info:  prio = ANDROID_LOG_INFO;  tag_lv = "I"; break;
        case Level::Warn:  prio = ANDROID_LOG_WARN;  tag_lv = "W"; break;
        case Level::Error: prio = ANDROID_LOG_ERROR; tag_lv = "E"; break;
        case Level::Report: prio = ANDROID_LOG_INFO; tag_lv = "R"; break;
    }
    __android_log_print(prio, "TheDarkness", "%s", buf);

    std::lock_guard<std::mutex> lock(g_log_lock);
    if (g_log_file) {
        std::fprintf(g_log_file, "[%s] %s\n", tag_lv, buf);
        std::fflush(g_log_file);
    }
}

void Flush() {
    std::lock_guard<std::mutex> lock(g_log_lock);
    if (g_log_file) std::fflush(g_log_file);
}

const std::string& Path() { return g_log_path; }

}  // namespace logx

namespace android_platform {

struct Status {
    bool has_xex = false;
    bool has_iso = false;
    bool has_update = false;
    bool has_code_so = false;
    bool has_shaders = false;
    bool vulkan_ok = false;
    bool engine_running = false;
    uint64_t shader_bytes = 0;
    std::string data_dir;
    std::string game_dir;
    std::string native_lib_dir;
    std::string code_so_path;
    std::string code_load_error;
    std::string vulkan_error;
};

namespace {

std::mutex g_state_lock;
Status g_status;
std::string g_cache_dir;
std::string g_custom_driver_dir;
std::string g_custom_driver_lib;
bool g_custom_driver_turbo = false;
ANativeWindow* g_window = nullptr;
std::atomic<uint32_t> g_surface_w{1280};
std::atomic<uint32_t> g_surface_h{720};
std::atomic<bool> g_running{false};
std::atomic<bool> g_paused{false};
std::thread g_render_thread;

// Vulkan probe/present context for live verification & fallback rendering
struct VkContext {
    VkInstance instance = VK_NULL_HANDLE;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    uint32_t family = 0;
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    VkFormat swap_format = VK_FORMAT_R8G8B8A8_UNORM;
    VkExtent2D swap_extent{};
    std::vector<VkImage> images;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkSemaphore sem_acquire = VK_NULL_HANDLE;
    VkSemaphore sem_render = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    bool ready = false;
};

bool ProbeVulkanCapsOnly() {
    if (!gpu::LoadVulkan()) {
        g_status.vulkan_ok = false;
        g_status.vulkan_error = "libvulkan.so unavailable";
        return false;
    }
    VkInstance inst = gpu::CreateVulkanInstance();
    if (!inst) {
        g_status.vulkan_ok = false;
        g_status.vulkan_error = "Vulkan 1.1+ instance creation failed";
        return false;
    }
    uint32_t count = 0;
    gpu::vkEnumeratePhysicalDevices(inst, &count, nullptr);
    if (count == 0) {
        gpu::vkDestroyInstance(inst, nullptr);
        g_status.vulkan_ok = false;
        g_status.vulkan_error = "No Vulkan physical devices";
        return false;
    }
    std::vector<VkPhysicalDevice> pds(count);
    gpu::vkEnumeratePhysicalDevices(inst, &count, pds.data());
    VkPhysicalDeviceProperties best_props{};
    gpu::VulkanCaps best_caps{};
    int best_rank = -1;
    std::string last_missing;
    for (VkPhysicalDevice pd : pds) {
        VkPhysicalDeviceProperties p{};
        gpu::vkGetPhysicalDeviceProperties(pd, &p);
        std::string missing;
        bool ok = gpu::VulkanUsable(pd, missing);
        if (!ok) {
            last_missing = missing;
            continue;
        }
        int rank = gpu::VulkanDeviceRank(p.deviceType);
        if (rank > best_rank) {
            best_rank = rank;
            best_props = p;
            best_caps = gpu::QueryVulkanCaps(pd);
        }
    }
    gpu::vkDestroyInstance(inst, nullptr);

    if (best_rank < 0) {
        g_status.vulkan_ok = false;
        g_status.vulkan_error = last_missing.empty() ? "No usable Vulkan GPU" : last_missing;
        return false;
    }
    g_status.vulkan_ok = true;
    g_status.vulkan_error.clear();
    android_perf::SetGpuInfo(best_props.deviceName, best_caps.api_version,
                             best_caps.has_bc_textures, best_caps.has_push_descriptor);
    return true;
}

bool InitVkSurfaceLoop(VkContext& vk, ANativeWindow* win) {
    if (!gpu::LoadVulkan()) return false;
    vk.instance = gpu::CreateVulkanInstance();
    if (!vk.instance) return false;

    VkAndroidSurfaceCreateInfoKHR si{VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR};
    si.window = win;
    if (gpu::vkCreateAndroidSurfaceKHR(vk.instance, &si, nullptr, &vk.surface) != VK_SUCCESS) {
        return false;
    }

    uint32_t count = 0;
    gpu::vkEnumeratePhysicalDevices(vk.instance, &count, nullptr);
    if (count == 0) return false;
    std::vector<VkPhysicalDevice> pds(count);
    gpu::vkEnumeratePhysicalDevices(vk.instance, &count, pds.data());
    vk.physical = pds[0];

    VkPhysicalDeviceProperties p{};
    gpu::vkGetPhysicalDeviceProperties(vk.physical, &p);
    gpu::VulkanCaps caps = gpu::QueryVulkanCaps(vk.physical);
    android_perf::SetGpuInfo(p.deviceName, caps.api_version, caps.has_bc_textures, caps.has_push_descriptor);

    uint32_t qcount = 0;
    gpu::vkGetPhysicalDeviceQueueFamilyProperties(vk.physical, &qcount, nullptr);
    std::vector<VkQueueFamilyProperties> qf(qcount);
    gpu::vkGetPhysicalDeviceQueueFamilyProperties(vk.physical, &qcount, qf.data());
    bool found_q = false;
    for (uint32_t i = 0; i < qcount; ++i) {
        VkBool32 present = VK_FALSE;
        gpu::vkGetPhysicalDeviceSurfaceSupportKHR(vk.physical, i, vk.surface, &present);
        if ((qf[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && present) {
            vk.family = i;
            found_q = true;
            break;
        }
    }
    if (!found_q) return false;

    float prio = 1.0f;
    VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qi.queueFamilyIndex = vk.family;
    qi.queueCount = 1;
    qi.pQueuePriorities = &prio;

    const char* dev_exts[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    VkDeviceCreateInfo di{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    di.queueCreateInfoCount = 1;
    di.pQueueCreateInfos = &qi;
    di.enabledExtensionCount = 1;
    di.ppEnabledExtensionNames = dev_exts;
    if (gpu::vkCreateDevice(vk.physical, &di, nullptr, &vk.device) != VK_SUCCESS) return false;

    auto get_dev = [&](const char* name) { return gpu::vkGetDeviceProcAddr(vk.device, name); };
    gpu::vkGetDeviceQueue = reinterpret_cast<PFN_vkGetDeviceQueue>(get_dev("vkGetDeviceQueue"));
    gpu::vkCreateSwapchainKHR = reinterpret_cast<PFN_vkCreateSwapchainKHR>(get_dev("vkCreateSwapchainKHR"));
    gpu::vkDestroySwapchainKHR = reinterpret_cast<PFN_vkDestroySwapchainKHR>(get_dev("vkDestroySwapchainKHR"));
    gpu::vkGetSwapchainImagesKHR = reinterpret_cast<PFN_vkGetSwapchainImagesKHR>(get_dev("vkGetSwapchainImagesKHR"));
    gpu::vkAcquireNextImageKHR = reinterpret_cast<PFN_vkAcquireNextImageKHR>(get_dev("vkAcquireNextImageKHR"));
    gpu::vkQueuePresentKHR = reinterpret_cast<PFN_vkQueuePresentKHR>(get_dev("vkQueuePresentKHR"));
    gpu::vkQueueSubmit = reinterpret_cast<PFN_vkQueueSubmit>(get_dev("vkQueueSubmit"));
    gpu::vkDeviceWaitIdle = reinterpret_cast<PFN_vkDeviceWaitIdle>(get_dev("vkDeviceWaitIdle"));
    gpu::vkCreateCommandPool = reinterpret_cast<PFN_vkCreateCommandPool>(get_dev("vkCreateCommandPool"));
    gpu::vkDestroyCommandPool = reinterpret_cast<PFN_vkDestroyCommandPool>(get_dev("vkDestroyCommandPool"));
    gpu::vkAllocateCommandBuffers = reinterpret_cast<PFN_vkAllocateCommandBuffers>(get_dev("vkAllocateCommandBuffers"));
    gpu::vkBeginCommandBuffer = reinterpret_cast<PFN_vkBeginCommandBuffer>(get_dev("vkBeginCommandBuffer"));
    gpu::vkEndCommandBuffer = reinterpret_cast<PFN_vkEndCommandBuffer>(get_dev("vkEndCommandBuffer"));
    gpu::vkResetCommandBuffer = reinterpret_cast<PFN_vkResetCommandBuffer>(get_dev("vkResetCommandBuffer"));
    gpu::vkCmdPipelineBarrier = reinterpret_cast<PFN_vkCmdPipelineBarrier>(get_dev("vkCmdPipelineBarrier"));
    gpu::vkCmdClearColorImage = reinterpret_cast<PFN_vkCmdClearColorImage>(get_dev("vkCmdClearColorImage"));
    gpu::vkCreateSemaphore = reinterpret_cast<PFN_vkCreateSemaphore>(get_dev("vkCreateSemaphore"));
    gpu::vkDestroySemaphore = reinterpret_cast<PFN_vkDestroySemaphore>(get_dev("vkDestroySemaphore"));
    auto create_fence = reinterpret_cast<PFN_vkCreateFence>(get_dev("vkCreateFence"));
    if (!gpu::vkGetDeviceQueue || !gpu::vkCreateSwapchainKHR || !gpu::vkAcquireNextImageKHR ||
        !gpu::vkQueuePresentKHR || !gpu::vkQueueSubmit || !gpu::vkCmdClearColorImage || !create_fence) {
        return false;
    }

    gpu::vkGetDeviceQueue(vk.device, vk.family, 0, &vk.queue);

    VkSurfaceCapabilitiesKHR sc{};
    gpu::vkGetPhysicalDeviceSurfaceCapabilitiesKHR(vk.physical, vk.surface, &sc);
    vk.swap_extent.width = sc.currentExtent.width != UINT32_MAX ? sc.currentExtent.width : g_surface_w.load();
    vk.swap_extent.height = sc.currentExtent.height != UINT32_MAX ? sc.currentExtent.height : g_surface_h.load();
    if (vk.swap_extent.width == 0 || vk.swap_extent.height == 0) return false;

    uint32_t img_count = std::min(std::max(sc.minImageCount, 3u), sc.maxImageCount ? sc.maxImageCount : 4u);
    VkSwapchainCreateInfoKHR sci{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    sci.surface = vk.surface;
    sci.minImageCount = img_count;
    sci.imageFormat = vk.swap_format;
    sci.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    sci.imageExtent = vk.swap_extent;
    sci.imageArrayLayers = 1;
    sci.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    sci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    sci.preTransform = sc.currentTransform;
    sci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    sci.presentMode = VK_PRESENT_MODE_FIFO_KHR;  // Safe on all mobile drivers
    sci.clipped = VK_TRUE;
    if (gpu::vkCreateSwapchainKHR(vk.device, &sci, nullptr, &vk.swapchain) != VK_SUCCESS) {
        return false;
    }

    uint32_t actual = 0;
    gpu::vkGetSwapchainImagesKHR(vk.device, vk.swapchain, &actual, nullptr);
    vk.images.resize(actual);
    gpu::vkGetSwapchainImagesKHR(vk.device, vk.swapchain, &actual, vk.images.data());

    VkCommandPoolCreateInfo cpi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cpi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    cpi.queueFamilyIndex = vk.family;
    gpu::vkCreateCommandPool(vk.device, &cpi, nullptr, &vk.pool);

    VkCommandBufferAllocateInfo cbai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    cbai.commandPool = vk.pool;
    cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cbai.commandBufferCount = 1;
    gpu::vkAllocateCommandBuffers(vk.device, &cbai, &vk.cmd);

    VkSemaphoreCreateInfo smi{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    gpu::vkCreateSemaphore(vk.device, &smi, nullptr, &vk.sem_acquire);
    gpu::vkCreateSemaphore(vk.device, &smi, nullptr, &vk.sem_render);

    VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    create_fence(vk.device, &fci, nullptr, &vk.fence);

    vk.ready = true;
    return true;
}

void DestroyVkSurfaceLoop(VkContext& vk) {
    if (vk.device && gpu::vkDeviceWaitIdle) gpu::vkDeviceWaitIdle(vk.device);
    if (vk.device) {
        auto destroy_fence = reinterpret_cast<PFN_vkDestroyFence>(gpu::vkGetDeviceProcAddr(vk.device, "vkDestroyFence"));
        if (vk.fence && destroy_fence) destroy_fence(vk.device, vk.fence, nullptr);
        if (vk.sem_acquire && gpu::vkDestroySemaphore) gpu::vkDestroySemaphore(vk.device, vk.sem_acquire, nullptr);
        if (vk.sem_render && gpu::vkDestroySemaphore) gpu::vkDestroySemaphore(vk.device, vk.sem_render, nullptr);
        if (vk.pool && gpu::vkDestroyCommandPool) gpu::vkDestroyCommandPool(vk.device, vk.pool, nullptr);
        if (vk.swapchain && gpu::vkDestroySwapchainKHR) gpu::vkDestroySwapchainKHR(vk.device, vk.swapchain, nullptr);
        if (gpu::vkDestroyDevice) gpu::vkDestroyDevice(vk.device, nullptr);
    }
    if (vk.surface && vk.instance && gpu::vkDestroySurfaceKHR) gpu::vkDestroySurfaceKHR(vk.instance, vk.surface, nullptr);
    if (vk.instance && gpu::vkDestroyInstance) gpu::vkDestroyInstance(vk.instance, nullptr);
    vk = {};
}

void RenderLoop() {
    android_perf::PinRenderThread();
    LOGR("Android render thread started (pinned to big cores)");

    VkContext vk;
    ANativeWindow* win = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_state_lock);
        win = g_window;
    }
    if (win) InitVkSurfaceLoop(vk, win);

    auto wait_fence = vk.device
        ? reinterpret_cast<PFN_vkWaitForFences>(gpu::vkGetDeviceProcAddr(vk.device, "vkWaitForFences"))
        : nullptr;
    auto reset_fence = vk.device
        ? reinterpret_cast<PFN_vkResetFences>(gpu::vkGetDeviceProcAddr(vk.device, "vkResetFences"))
        : nullptr;

    float phase = 0.0f;
    while (g_running.load(std::memory_order_acquire)) {
        if (g_paused.load(std::memory_order_acquire) || !vk.ready) {
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
            continue;
        }
        android_perf::BeginFrame();

        if (wait_fence && reset_fence) {
            wait_fence(vk.device, 1, &vk.fence, VK_TRUE, UINT64_MAX);
            uint32_t img_idx = 0;
            VkResult r = gpu::vkAcquireNextImageKHR(vk.device, vk.swapchain, 100000000ull,
                                                    vk.sem_acquire, VK_NULL_HANDLE, &img_idx);
            if (r == VK_SUCCESS || r == VK_SUBOPTIMAL_KHR) {
                reset_fence(vk.device, 1, &vk.fence);
                gpu::vkResetCommandBuffer(vk.cmd, 0);
                VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
                bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
                gpu::vkBeginCommandBuffer(vk.cmd, &bi);

                VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
                VkImageMemoryBarrier to_dst{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
                to_dst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                to_dst.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
                to_dst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                to_dst.image = vk.images[img_idx];
                to_dst.subresourceRange = range;
                gpu::vkCmdPipelineBarrier(vk.cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                          VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &to_dst);

                // Subtle obsidian/crimson ambient pulse (The Darkness atmosphere)
                phase += 0.018f;
                float pulse = 0.5f + 0.5f * std::sin(phase);
                VkClearColorValue cc{{0.043f + pulse * 0.045f, 0.025f + pulse * 0.01f, 0.048f, 1.0f}};
                gpu::vkCmdClearColorImage(vk.cmd, vk.images[img_idx], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                          &cc, 1, &range);

                VkImageMemoryBarrier to_present{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
                to_present.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                to_present.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                to_present.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
                to_present.image = vk.images[img_idx];
                to_present.subresourceRange = range;
                gpu::vkCmdPipelineBarrier(vk.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                          VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &to_present);
                gpu::vkEndCommandBuffer(vk.cmd);

                VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
                VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
                si.waitSemaphoreCount = 1;
                si.pWaitSemaphores = &vk.sem_acquire;
                si.pWaitDstStageMask = &wait_stage;
                si.commandBufferCount = 1;
                si.pCommandBuffers = &vk.cmd;
                si.signalSemaphoreCount = 1;
                si.pSignalSemaphores = &vk.sem_render;
                gpu::vkQueueSubmit(vk.queue, 1, &si, vk.fence);

                VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
                pi.waitSemaphoreCount = 1;
                pi.pWaitSemaphores = &vk.sem_render;
                pi.swapchainCount = 1;
                pi.pSwapchains = &vk.swapchain;
                pi.pImageIndices = &img_idx;
                gpu::vkQueuePresentKHR(vk.queue, &pi);
            }
        }

        android_perf::EndFrame();
        android_perf::PaceFrame();
    }

    DestroyVkSurfaceLoop(vk);
    LOGR("Android render thread stopped");
}

}  // namespace

static std::string JsonEsc(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        if (c == '\\') out += "\\\\";
        else if (c == '"') out += "\\\"";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') continue;
        else out += c;
    }
    return out;
}

static bool ReadBinaryFile(const fs::path& p, std::vector<uint8_t>& out) {
    std::ifstream f(p, std::ios::binary | std::ios::ate);
    if (!f) return false;
    auto sz = f.tellg();
    if (sz <= 0) return false;
    out.resize(size_t(sz));
    f.seekg(0, std::ios::beg);
    return bool(f.read(reinterpret_cast<char*>(out.data()), sz));
}

void Initialize(const std::string& files_dir, const std::string& cache_dir, const std::string& native_lib_dir) {
    setenv("TMPDIR", cache_dir.c_str(), 1);
    {
        std::lock_guard<std::mutex> lock(g_state_lock);
        g_status.data_dir = files_dir;
        g_status.game_dir = files_dir + "/assets";
        g_status.native_lib_dir = native_lib_dir;
        g_cache_dir = cache_dir;
    }
    logx::Init(files_dir + "/logs", "DarknessAndroid", false);
    android_perf::Init();
    ProbeVulkanCapsOnly();
    LOGR("Initialized Android platform: files='%s', cache='%s', nativeLibs='%s'",
         files_dir.c_str(), cache_dir.c_str(), native_lib_dir.c_str());
}

void SetCustomVulkanDriver(const std::string& driver_dir, const std::string& library_name, bool turbo) {
    std::lock_guard<std::mutex> lock(g_state_lock);
    g_custom_driver_dir = driver_dir;
    g_custom_driver_lib = library_name;
    g_custom_driver_turbo = turbo;
    if (!driver_dir.empty() && !library_name.empty()) {
        LOGR("Custom Vulkan driver configured: dir='%s', lib='%s', turbo=%d",
             driver_dir.c_str(), library_name.c_str(), turbo ? 1 : 0);
    } else {
        LOGR("Vulkan driver configured: System default (turbo=%d)", turbo ? 1 : 0);
    }
}

std::string CustomVulkanDriverDir() {
    std::lock_guard<std::mutex> lock(g_state_lock);
    return g_custom_driver_dir;
}

std::string CustomVulkanDriverLib() {
    std::lock_guard<std::mutex> lock(g_state_lock);
    return g_custom_driver_lib;
}

bool CustomVulkanDriverTurbo() {
    std::lock_guard<std::mutex> lock(g_state_lock);
    return g_custom_driver_turbo;
}

std::string NativeLibDir() {
    std::lock_guard<std::mutex> lock(g_state_lock);
    return g_status.native_lib_dir;
}

std::string CacheDir() {
    std::lock_guard<std::mutex> lock(g_state_lock);
    return g_cache_dir;
}

void ScanGameFiles(const std::string& game_dir) {
    std::lock_guard<std::mutex> lock(g_state_lock);
    g_status.game_dir = game_dir;
    g_status.has_xex = false;
    g_status.has_iso = false;
    g_status.has_update = false;
    g_status.has_code_so = false;
    g_status.code_so_path.clear();
    g_status.code_load_error.clear();

    std::error_code ec;
    if (fs::exists(game_dir, ec) && fs::is_directory(game_dir, ec)) {
        for (const auto& entry : fs::directory_iterator(game_dir, ec)) {
            if (!entry.is_regular_file()) continue;
            std::string name = entry.path().filename().string();
            std::string lower = name;
            std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);
            if (lower == "default.xex") g_status.has_xex = true;
            if (lower.size() > 4 && lower.substr(lower.size() - 4) == ".iso") g_status.has_iso = true;
            if (name.rfind("TU_", 0) == 0) g_status.has_update = true;
            if (lower == "libdarkness_code.so") {
                g_status.has_code_so = true;
                g_status.code_so_path = entry.path().string();
            }
        }
    }
    std::vector<std::string> candidates;
    // Check basename first: when useLegacyPackaging=false (Android 15 16KB aligned APK),
    // System.loadLibrary("darkness_code") loads it directly from base.apk!
    candidates.push_back("libdarkness_code.so");
    if (!g_status.native_lib_dir.empty()) {
        candidates.push_back(g_status.native_lib_dir + "/libdarkness_code.so");
    }
    candidates.push_back(g_status.data_dir + "/libdarkness_code.so");

    if (!g_status.has_code_so) {
        std::string last_err;
        for (const std::string& path : candidates) {
            void* h = dlopen(path.c_str(), RTLD_NOLOAD);
            if (!h) h = dlopen(path.c_str(), RTLD_LAZY | RTLD_GLOBAL);
            if (h) {
                if (!dlsym(h, "PPCFuncMappings")) {
                    last_err = path + ": loaded but missing PPCFuncMappings export";
                    continue;
                }
                g_status.has_code_so = true;
                g_status.code_so_path = path;
                last_err.clear();
                LOGR("Found & loaded compiled game code: %s", path.c_str());
                break;
            }
            const char* e = dlerror();
            last_err = path + ": " + (e ? e : "dlopen returned null");
        }
        if (!g_status.has_code_so) {
            g_status.code_load_error = last_err;
            LOGR("libdarkness_code.so not loaded (%s)", last_err.c_str());
        }
    }
    g_status.has_shaders = false;
    g_status.shader_bytes = 0;
    {
        fs::path spv = fs::path(g_status.data_dir) / "share" / "shaders_spirv.bin";
        std::error_code sec;
        if (fs::exists(spv, sec) && fs::is_regular_file(spv, sec)) {
            g_status.shader_bytes = fs::file_size(spv, sec);
            g_status.has_shaders = g_status.shader_bytes > 16;
        }
    }
    LOGR("Scanned '%s': xex=%d iso=%d tu=%d code_so=%d shaders=%lluB path='%s'",
         game_dir.c_str(), int(g_status.has_xex), int(g_status.has_iso),
         int(g_status.has_update), int(g_status.has_code_so),
         static_cast<unsigned long long>(g_status.shader_bytes), g_status.code_so_path.c_str());
}

std::string StatusJson() {
    std::lock_guard<std::mutex> lock(g_state_lock);
    std::ostringstream os;
    os << "{"
       << "\"hasXex\":" << (g_status.has_xex ? "true" : "false") << ","
       << "\"hasIso\":" << (g_status.has_iso ? "true" : "false") << ","
       << "\"hasUpdate\":" << (g_status.has_update ? "true" : "false") << ","
       << "\"hasCodeSo\":" << (g_status.has_code_so ? "true" : "false") << ","
       << "\"hasShaders\":" << (g_status.has_shaders ? "true" : "false") << ","
       << "\"shaderBytes\":" << g_status.shader_bytes << ","
       << "\"vulkanOk\":" << (g_status.vulkan_ok ? "true" : "false") << ","
       << "\"engineRunning\":" << (g_status.engine_running ? "true" : "false") << ","
       << "\"codeSoPath\":\"" << JsonEsc(g_status.code_so_path) << "\","
       << "\"codeError\":\"" << JsonEsc(g_status.code_load_error) << "\","
       << "\"ready\":" << ((g_status.has_xex || g_status.has_iso) && g_status.has_code_so && g_status.vulkan_ok ? "true" : "false")
       << "}";
    return os.str();
}

static bool TryBootRealGame() {
    std::string code_so, game_dir, data_dir;
    bool has_xex = false;
    {
        std::lock_guard<std::mutex> lock(g_state_lock);
        if (g_status.engine_running) return true;
        code_so = g_status.code_so_path;
        game_dir = g_status.game_dir;
        data_dir = g_status.data_dir;
        has_xex = g_status.has_xex;
    }
    if (code_so.empty() || !has_xex) return false;

    LOGR("boot: TryBootRealGame code_so='%s' game_dir='%s' data_dir='%s'",
         code_so.c_str(), game_dir.c_str(), data_dir.c_str());
    if (!dispatch::Load(code_so)) {
        std::lock_guard<std::mutex> lock(g_state_lock);
        g_status.code_load_error = dispatch::LastLoadError();
        LOGE("boot: dispatch::Load failed: %s", g_status.code_load_error.c_str());
        return false;
    }
    std::vector<uint8_t> xex_bytes, tu_bytes;
    if (!ReadBinaryFile(fs::path(game_dir) / "default.xex", xex_bytes)) {
        LOGE("boot: failed to read %s/default.xex", game_dir.c_str());
        return false;
    }
    LOGR("boot: read default.xex (%zu bytes)", xex_bytes.size());
    // Optional Title Update package
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(game_dir, ec)) {
        if (!e.is_regular_file()) continue;
        std::string n = e.path().filename().string();
        if (n.rfind("TU_", 0) == 0) {
            ReadBinaryFile(e.path(), tu_bytes);
            LOGR("boot: read title update %s (%zu bytes)", n.c_str(), tu_bytes.size());
            break;
        }
    }
    LOGR("boot: calling kernel::Boot...");
    if (!kernel::Boot(xex_bytes, tu_bytes, "default.xex", game_dir, data_dir)) {
        LOGE("boot: kernel::Boot failed");
        return false;
    }
    LOGR("boot: kernel::Boot succeeded!");
    std::lock_guard<std::mutex> lock(g_state_lock);
    g_status.engine_running = true;
    return true;
}

static std::string TailFile(const fs::path& path, size_t max_bytes) {
    std::error_code ec;
    if (!fs::exists(path, ec)) return {};
    auto sz = fs::file_size(path, ec);
    if (ec || sz == 0) return {};
    std::ifstream f(path, std::ios::binary);
    if (!f) return {};
    if (sz > max_bytes) {
        f.seekg(std::streamoff(sz - max_bytes), std::ios::beg);
    }
    std::string out(std::min<uint64_t>(sz, max_bytes), '\0');
    f.read(out.data(), std::streamsize(out.size()));
    return out;
}

std::string ReadLogsText() {
    std::string data_dir;
    {
        std::lock_guard<std::mutex> lock(g_state_lock);
        data_dir = g_status.data_dir;
    }
    if (data_dir.empty()) return "Log directory not initialized yet.";
    fs::path logs = fs::path(data_dir) / "logs";
    std::ostringstream os;

    std::string crash = TailFile(logs / "crash_last.txt", 16384);
    if (!crash.empty()) os << crash << "\n";

    std::string jcrash = TailFile(logs / "java_crash_last.txt", 16384);
    if (!jcrash.empty()) os << "=== JAVA CRASH ===\n" << jcrash << "\n=== END JAVA CRASH ===\n\n";

    std::string prev = TailFile(logs / "DarknessAndroid.prev.log", 24576);
    if (!prev.empty()) os << "=== PREVIOUS RUN LOG ===\n" << prev << "\n";

    std::string cur = TailFile(logs / "DarknessAndroid.log", 24576);
    if (!cur.empty()) os << "=== CURRENT RUN LOG ===\n" << cur << "\n";

    std::string res = os.str();
    return res.empty() ? "No logs recorded yet." : res;
}

void OnSurfaceCreated(ANativeWindow* window, int width, int height) {
    {
        std::lock_guard<std::mutex> lock(g_state_lock);
        if (g_window) ANativeWindow_release(g_window);
        g_window = window;
        if (g_window) ANativeWindow_acquire(g_window);
    }
    g_surface_w.store(uint32_t(std::max(1, width)));
    g_surface_h.store(uint32_t(std::max(1, height)));

    if (!g_running.exchange(true)) {
        g_paused.store(false);
        g_render_thread = std::thread([] {
            if (TryBootRealGame()) {
                // Real sdk/runtime/gpu/vulkan.cpp owns ANativeWindow from here on!
                LOGR("Real game runtime booted! VulkanBackend owns the ANativeWindow.");
                return;
            }
            // Preview/diagnostic loop when game assets or libdarkness_code.so are missing.
            RenderLoop();
        });
    } else {
        g_paused.store(false);
    }
}

void OnSurfaceChanged(int width, int height) {
    g_surface_w.store(uint32_t(std::max(1, width)));
    g_surface_h.store(uint32_t(std::max(1, height)));
}

void OnSurfaceDestroyed() {
    g_paused.store(true);
    g_running.store(false);
    if (g_render_thread.joinable()) g_render_thread.join();
    std::lock_guard<std::mutex> lock(g_state_lock);
    if (g_window) {
        ANativeWindow_release(g_window);
        g_window = nullptr;
    }
}

void OnPause() { g_paused.store(true); }
void OnResume() { g_paused.store(false); }

std::string DataDir() {
    std::lock_guard<std::mutex> lock(g_state_lock);
    return g_status.data_dir;
}

void* NativeWindow() {
    std::lock_guard<std::mutex> lock(g_state_lock);
    return g_window;
}

uint32_t SurfaceWidth() { return g_surface_w.load(); }
uint32_t SurfaceHeight() { return g_surface_h.load(); }

}  // namespace android_platform
