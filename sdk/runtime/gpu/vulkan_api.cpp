#include "gpu/vulkan_api.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <vector>

#include "app/app.h"
#include "core/diag.h"
#include "core/log.h"
#ifndef _WIN32
#include <dlfcn.h>
#endif
#if defined(__ANDROID__) && defined(HAS_ADRENOTOOLS)
#include <adrenotools/driver.h>
#include <string>
namespace android_platform {
std::string CustomVulkanDriverDir();
std::string CustomVulkanDriverLib();
bool CustomVulkanDriverTurbo();
std::string NativeLibDir();
std::string CacheDir();
}  // namespace android_platform
#endif

namespace gpu {

#define VK_DEFINE_FUNCTION(name) PFN_##name name = nullptr;
PFN_vkGetInstanceProcAddr vkGetInstanceProcAddr = nullptr;
VK_GLOBAL_FUNCTIONS(VK_DEFINE_FUNCTION)
VK_INSTANCE_FUNCTIONS(VK_DEFINE_FUNCTION)
VK_DEVICE_FUNCTIONS(VK_DEFINE_FUNCTION)
VK_OPTIONAL_DEVICE_FUNCTIONS(VK_DEFINE_FUNCTION)
#undef VK_DEFINE_FUNCTION

namespace {

// descriptor limits the renderer's tables need
constexpr uint32_t kMinSampledImages = 48;  // the title's 32 textures a stage and a renderer's own past them
constexpr uint32_t kMinSamplers = 32;
constexpr uint32_t kMinDynamicBuffers = 7;  // the draw's constant buffers
constexpr uint32_t kMinColorAttachments = 8;
constexpr uint32_t kMinStageComponents = 128;  // 16 interpolators and a renderer's own past them

bool HasExtension(const std::vector<VkExtensionProperties>& list, const char* name) {
    auto named = [&](const VkExtensionProperties& e) { return std::strcmp(e.extensionName, name) == 0; };
    return std::any_of(list.begin(), list.end(), named);
}

}  // namespace

bool LoadVulkan() {
#ifdef _WIN32
    // kept to the exit: a renderer swapped in later loads it again
    static HMODULE dll = LoadLibraryW(L"vulkan-1.dll");
    if (!dll) return false;
    auto proc = reinterpret_cast<void*>(GetProcAddress(dll, "vkGetInstanceProcAddr"));
#else
    static void* dll = nullptr;
    if (!dll) {
#if defined(__ANDROID__) && defined(HAS_ADRENOTOOLS)
        std::string drv_dir = android_platform::CustomVulkanDriverDir();
        std::string drv_lib = android_platform::CustomVulkanDriverLib();
        bool turbo = android_platform::CustomVulkanDriverTurbo();
        if (!drv_dir.empty() && !drv_lib.empty()) {
            std::string hook_dir = android_platform::NativeLibDir();
            std::string tmp_dir = android_platform::CacheDir();
            if (drv_dir.back() != '/') drv_dir.push_back('/');
            if (!hook_dir.empty() && hook_dir.back() != '/') hook_dir.push_back('/');
            if (!tmp_dir.empty() && tmp_dir.back() != '/') tmp_dir.push_back('/');
            LOGR("gpu(driver): loading custom Vulkan driver '%s' from '%s' (hooks='%s', turbo=%d)",
                 drv_lib.c_str(), drv_dir.c_str(), hook_dir.c_str(), turbo ? 1 : 0);
            dll = adrenotools_open_libvulkan(
                RTLD_NOW | RTLD_LOCAL,
                ADRENOTOOLS_DRIVER_CUSTOM,
                tmp_dir.empty() ? nullptr : tmp_dir.c_str(),
                hook_dir.c_str(),
                drv_dir.c_str(),
                drv_lib.c_str(),
                nullptr,
                nullptr);
            if (dll) {
                LOGR("gpu(driver): custom Vulkan driver '%s' loaded successfully", drv_lib.c_str());
                if (turbo) {
                    adrenotools_set_turbo(true);
                    LOGR("gpu(driver): Adreno turbo clocks enabled");
                }
            } else {
                const char* err = dlerror();
                LOGE("gpu(driver): failed to load custom driver '%s': %s — falling back to system libvulkan.so",
                     drv_lib.c_str(), err ? err : "unknown error");
            }
        } else if (turbo) {
            adrenotools_set_turbo(true);
            LOGR("gpu(driver): Adreno turbo clocks enabled on system driver");
        }
#endif
        if (!dll) {
            dll = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
            if (!dll) dll = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
            if (dll) LOGR("gpu(driver): loaded system libvulkan.so");
        }
    }
    if (!dll) return false;
    auto proc = dlsym(dll, "vkGetInstanceProcAddr");
#endif
    vkGetInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(proc);
    if (!vkGetInstanceProcAddr) return false;
#define VK_LOAD_GLOBAL(name) name = reinterpret_cast<PFN_##name>(vkGetInstanceProcAddr(nullptr, #name));
    VK_GLOBAL_FUNCTIONS(VK_LOAD_GLOBAL)
#undef VK_LOAD_GLOBAL
    return vkCreateInstance && vkEnumerateInstanceExtensionProperties && vkEnumerateInstanceVersion;
}

VkInstance CreateVulkanInstance() {
    uint32_t version = 0;
    vkEnumerateInstanceVersion(&version);
#ifdef __ANDROID__
    if (version < VK_API_VERSION_1_1) return VK_NULL_HANDLE;
    uint32_t target_api = version >= VK_API_VERSION_1_3 ? VK_API_VERSION_1_3 : version;
#else
    if (version < VK_API_VERSION_1_3) return VK_NULL_HANDLE;
    uint32_t target_api = VK_API_VERSION_1_3;
#endif
    VkApplicationInfo ai{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    ai.pApplicationName = app::kGame.log;
    ai.apiVersion = target_api;
    uint32_t n = 0;
    vkEnumerateInstanceExtensionProperties(nullptr, &n, nullptr);
    std::vector<VkExtensionProperties> have(n);
    vkEnumerateInstanceExtensionProperties(nullptr, &n, have.data());
#ifdef _WIN32
    std::vector<const char*> names = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WIN32_SURFACE_EXTENSION_NAME};
#elif defined(__ANDROID__)
    std::vector<const char*> names = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_ANDROID_SURFACE_EXTENSION_NAME};
#else
    std::vector<const char*> names = {VK_KHR_SURFACE_EXTENSION_NAME};
#endif
    // HDR10's colour space, where the loader has it
    if (HasExtension(have, VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME)) {
        names.push_back(VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME);
    }
    VkInstanceCreateInfo ci{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ci.pApplicationInfo = &ai;
    ci.enabledExtensionCount = uint32_t(names.size());
    ci.ppEnabledExtensionNames = names.data();
    // the Khronos validation layer, where the Vulkan SDK installed it
    const char* validation = "VK_LAYER_KHRONOS_validation";
    if (diag::kDebug && std::getenv("XEX_VULKAN_DEBUG")) {
        ci.enabledLayerCount = 1;
        ci.ppEnabledLayerNames = &validation;
    }
    VkInstance instance = VK_NULL_HANDLE;
    VkResult r = vkCreateInstance(&ci, nullptr, &instance);
    if (r == VK_ERROR_LAYER_NOT_PRESENT) {
        ci.enabledLayerCount = 0;
        r = vkCreateInstance(&ci, nullptr, &instance);
    }
    if (r != VK_SUCCESS) return VK_NULL_HANDLE;
    LoadInstanceFunctions(instance);
    return instance;
}

void LoadInstanceFunctions(VkInstance instance) {
#define VK_LOAD_INSTANCE(name) name = reinterpret_cast<PFN_##name>(vkGetInstanceProcAddr(instance, #name));
    VK_INSTANCE_FUNCTIONS(VK_LOAD_INSTANCE)
#undef VK_LOAD_INSTANCE
}

#ifdef __ANDROID__
namespace {

VkPipelineStageFlags Stage2To1(VkPipelineStageFlags2 s) {
    if (!s) return VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
    VkPipelineStageFlags out = 0;
    if (s & VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT) out |= VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
    if (s & VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT) out |= VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT;
    if (s & VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT) out |= VK_PIPELINE_STAGE_VERTEX_INPUT_BIT;
    if (s & VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT) out |= VK_PIPELINE_STAGE_VERTEX_SHADER_BIT;
    if (s & VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT) out |= VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    if (s & VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT) out |= VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    if (s & VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT) out |= VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    if (s & VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT) out |= VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    if (s & VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT) out |= VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    if (s & (VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT |
             VK_PIPELINE_STAGE_2_COPY_BIT | VK_PIPELINE_STAGE_2_CLEAR_BIT))
        out |= VK_PIPELINE_STAGE_TRANSFER_BIT;
    if (s & VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT) out |= VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
    if (s & VK_PIPELINE_STAGE_2_HOST_BIT) out |= VK_PIPELINE_STAGE_HOST_BIT;
    if (s & VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT) out |= VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT;
    if (s & VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT) out |= VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    return out ? out : VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
}

VkAccessFlags Access2To1(VkAccessFlags2 a) {
    return VkAccessFlags(a & 0x0000FFFFull);
}

VKAPI_ATTR void VKAPI_CALL AndroidPipelineBarrier2Fallback(VkCommandBuffer cmd, const VkDependencyInfo* info) {
    if (!info || !vkCmdPipelineBarrier) return;
    VkPipelineStageFlags src_stage = 0, dst_stage = 0;
    std::vector<VkMemoryBarrier> mb(info->memoryBarrierCount);
    for (uint32_t i = 0; i < info->memoryBarrierCount; i++) {
        src_stage |= Stage2To1(info->pMemoryBarriers[i].srcStageMask);
        dst_stage |= Stage2To1(info->pMemoryBarriers[i].dstStageMask);
        mb[i] = {VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr,
                 Access2To1(info->pMemoryBarriers[i].srcAccessMask),
                 Access2To1(info->pMemoryBarriers[i].dstAccessMask)};
    }
    std::vector<VkBufferMemoryBarrier> bb(info->bufferMemoryBarrierCount);
    for (uint32_t i = 0; i < info->bufferMemoryBarrierCount; i++) {
        const auto& b = info->pBufferMemoryBarriers[i];
        src_stage |= Stage2To1(b.srcStageMask);
        dst_stage |= Stage2To1(b.dstStageMask);
        bb[i] = {VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, nullptr,
                 Access2To1(b.srcAccessMask), Access2To1(b.dstAccessMask),
                 b.srcQueueFamilyIndex, b.dstQueueFamilyIndex, b.buffer, b.offset, b.size};
    }
    std::vector<VkImageMemoryBarrier> ib(info->imageMemoryBarrierCount);
    for (uint32_t i = 0; i < info->imageMemoryBarrierCount; i++) {
        const auto& b = info->pImageMemoryBarriers[i];
        src_stage |= Stage2To1(b.srcStageMask);
        dst_stage |= Stage2To1(b.dstStageMask);
        ib[i] = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr,
                 Access2To1(b.srcAccessMask), Access2To1(b.dstAccessMask),
                 b.oldLayout, b.newLayout,
                 b.srcQueueFamilyIndex, b.dstQueueFamilyIndex, b.image, b.subresourceRange};
    }
    if (!src_stage) src_stage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
    if (!dst_stage) dst_stage = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
    vkCmdPipelineBarrier(cmd, src_stage, dst_stage, info->dependencyFlags,
                         uint32_t(mb.size()), mb.data(),
                         uint32_t(bb.size()), bb.data(),
                         uint32_t(ib.size()), ib.data());
}

VKAPI_ATTR VkResult VKAPI_CALL AndroidQueueSubmit2Fallback(VkQueue q, uint32_t count,
                                                         const VkSubmitInfo2* submits, VkFence fence) {
    if (!vkQueueSubmit) return VK_ERROR_FEATURE_NOT_PRESENT;
    std::vector<VkSubmitInfo> si(count);
    std::vector<VkTimelineSemaphoreSubmitInfo> tsi(count);
    std::vector<std::vector<VkSemaphore>> wait_s(count), sig_s(count);
    std::vector<std::vector<VkPipelineStageFlags>> wait_stages(count);
    std::vector<std::vector<uint64_t>> wait_v(count), sig_v(count);
    std::vector<std::vector<VkCommandBuffer>> cmds(count);
    for (uint32_t i = 0; i < count; i++) {
        const auto& src = submits[i];
        wait_s[i].resize(src.waitSemaphoreInfoCount);
        wait_stages[i].resize(src.waitSemaphoreInfoCount);
        wait_v[i].resize(src.waitSemaphoreInfoCount);
        for (uint32_t j = 0; j < src.waitSemaphoreInfoCount; j++) {
            wait_s[i][j] = src.pWaitSemaphoreInfos[j].semaphore;
            wait_stages[i][j] = Stage2To1(src.pWaitSemaphoreInfos[j].stageMask);
            wait_v[i][j] = src.pWaitSemaphoreInfos[j].value;
        }
        sig_s[i].resize(src.signalSemaphoreInfoCount);
        sig_v[i].resize(src.signalSemaphoreInfoCount);
        for (uint32_t j = 0; j < src.signalSemaphoreInfoCount; j++) {
            sig_s[i][j] = src.pSignalSemaphoreInfos[j].semaphore;
            sig_v[i][j] = src.pSignalSemaphoreInfos[j].value;
        }
        cmds[i].resize(src.commandBufferInfoCount);
        for (uint32_t j = 0; j < src.commandBufferInfoCount; j++) {
            cmds[i][j] = src.pCommandBufferInfos[j].commandBuffer;
        }
        tsi[i] = {VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
        tsi[i].waitSemaphoreValueCount = uint32_t(wait_v[i].size());
        tsi[i].pWaitSemaphoreValues = wait_v[i].data();
        tsi[i].signalSemaphoreValueCount = uint32_t(sig_v[i].size());
        tsi[i].pSignalSemaphoreValues = sig_v[i].data();
        si[i] = {VK_STRUCTURE_TYPE_SUBMIT_INFO, &tsi[i]};
        si[i].waitSemaphoreCount = uint32_t(wait_s[i].size());
        si[i].pWaitSemaphores = wait_s[i].data();
        si[i].pWaitDstStageMask = wait_stages[i].data();
        si[i].commandBufferCount = uint32_t(cmds[i].size());
        si[i].pCommandBuffers = cmds[i].data();
        si[i].signalSemaphoreCount = uint32_t(sig_s[i].size());
        si[i].pSignalSemaphores = sig_s[i].data();
    }
    return vkQueueSubmit(q, count, si.data(), fence);
}

bool OptionalOnAndroid(const char* name) {
    // Allow fallback KHR / 1.0 adapters and optional dynamic-state-1.3 functions on Vulkan 1.1/1.2 mobile drivers
    static const char* const kOptional[] = {
        "vkQueueSubmit2", "vkCmdPipelineBarrier2", "vkCmdBeginRendering", "vkCmdEndRendering",
        "vkWaitSemaphores", "vkGetSemaphoreCounterValue", "vkCmdPushDescriptorSetKHR",
        "vkCmdSetPrimitiveTopology", "vkCmdSetPrimitiveRestartEnable", "vkCmdSetCullMode",
        "vkCmdSetFrontFace", "vkCmdSetDepthTestEnable", "vkCmdSetDepthWriteEnable",
        "vkCmdSetDepthCompareOp", "vkCmdSetStencilTestEnable", "vkCmdSetStencilOp",
        "vkCmdSetDepthBiasEnable", "vkGetBufferDeviceAddress",
    };
    for (const char* o : kOptional) {
        if (std::strcmp(name, o) == 0) return true;
    }
    return false;
}

}  // namespace
#endif

const char* LoadDeviceFunctions(VkDevice device) {
    const char* missing = nullptr;
#ifdef __ANDROID__
#define VK_LOAD_DEVICE(name)                                                               \
    name = reinterpret_cast<PFN_##name>(vkGetDeviceProcAddr(device, #name));               \
    if (!name) name = reinterpret_cast<PFN_##name>(vkGetDeviceProcAddr(device, #name "KHR")); \
    if (!name) name = reinterpret_cast<PFN_##name>(vkGetDeviceProcAddr(device, #name "EXT")); \
    if (!name && !OptionalOnAndroid(#name) && !missing) missing = #name;
    VK_DEVICE_FUNCTIONS(VK_LOAD_DEVICE)
#undef VK_LOAD_DEVICE
    if (!vkCmdPipelineBarrier2) vkCmdPipelineBarrier2 = AndroidPipelineBarrier2Fallback;
    if (!vkQueueSubmit2) vkQueueSubmit2 = AndroidQueueSubmit2Fallback;
#else
#define VK_LOAD_DEVICE(name)                                                  \
    name = reinterpret_cast<PFN_##name>(vkGetDeviceProcAddr(device, #name)); \
    if (!name && !missing) missing = #name;
    VK_DEVICE_FUNCTIONS(VK_LOAD_DEVICE)
#undef VK_LOAD_DEVICE
#endif
#define VK_LOAD_OPTIONAL(name) name = reinterpret_cast<PFN_##name>(vkGetDeviceProcAddr(device, #name));
    VK_OPTIONAL_DEVICE_FUNCTIONS(VK_LOAD_OPTIONAL)
#undef VK_LOAD_OPTIONAL
    return missing;
}

VulkanCaps QueryVulkanCaps(VkPhysicalDevice pd) {
    VulkanCaps caps;
    VkPhysicalDeviceProperties p{};
    vkGetPhysicalDeviceProperties(pd, &p);
    caps.api_version = p.apiVersion;

    uint32_t n = 0;
    vkEnumerateDeviceExtensionProperties(pd, nullptr, &n, nullptr);
    std::vector<VkExtensionProperties> ext(n);
    vkEnumerateDeviceExtensionProperties(pd, nullptr, &n, ext.data());
    caps.has_push_descriptor = HasExtension(ext, VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME);

    VkPhysicalDeviceVulkan13Features f13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    VkPhysicalDeviceVulkan12Features f12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    VkPhysicalDeviceFeatures2 f{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    if (p.apiVersion >= VK_API_VERSION_1_3) {
        f12.pNext = &f13;
        f.pNext = &f12;
    } else if (p.apiVersion >= VK_API_VERSION_1_2) {
        f.pNext = &f12;
    }
    vkGetPhysicalDeviceFeatures2(pd, &f);
    caps.has_bc_textures = f.features.textureCompressionBC == VK_TRUE;
    caps.has_independent_blend = f.features.independentBlend == VK_TRUE;
    caps.has_clip_distance = f.features.shaderClipDistance == VK_TRUE;
    caps.has_anisotropy = f.features.samplerAnisotropy == VK_TRUE;
    caps.has_timeline_semaphore = (p.apiVersion >= VK_API_VERSION_1_2 && f12.timelineSemaphore == VK_TRUE);
    caps.has_dynamic_rendering = (p.apiVersion >= VK_API_VERSION_1_3 && f13.dynamicRendering == VK_TRUE) ||
                                 HasExtension(ext, VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME);
    caps.has_sync2 = (p.apiVersion >= VK_API_VERSION_1_3 && f13.synchronization2 == VK_TRUE) ||
                     HasExtension(ext, VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME);

    constexpr VkFormatFeatureFlags depth_need =
        VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    VkFormatProperties fp{};
    vkGetPhysicalDeviceFormatProperties(pd, VK_FORMAT_D32_SFLOAT_S8_UINT, &fp);
    if ((fp.optimalTilingFeatures & depth_need) == depth_need) {
        caps.depth_format = VK_FORMAT_D32_SFLOAT_S8_UINT;
    } else {
        vkGetPhysicalDeviceFormatProperties(pd, VK_FORMAT_D24_UNORM_S8_UINT, &fp);
        caps.depth_format = (fp.optimalTilingFeatures & depth_need) == depth_need ? VK_FORMAT_D24_UNORM_S8_UINT
                                                                                  : VK_FORMAT_UNDEFINED;
    }
#ifdef __ANDROID__
    caps.preferred_swap_format = VK_FORMAT_R8G8B8A8_UNORM;
#endif
    return caps;
}

bool VulkanUsable(VkPhysicalDevice pd, std::string& missing) {
    VkPhysicalDeviceProperties p;
    vkGetPhysicalDeviceProperties(pd, &p);
    VulkanCaps caps = QueryVulkanCaps(pd);
    uint32_t n = 0;
    vkEnumerateDeviceExtensionProperties(pd, nullptr, &n, nullptr);
    std::vector<VkExtensionProperties> ext(n);
    vkEnumerateDeviceExtensionProperties(pd, nullptr, &n, ext.data());
    if (!HasExtension(ext, VK_KHR_SWAPCHAIN_EXTENSION_NAME)) {
        missing = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
        return false;
    }
#ifdef __ANDROID__
    if (p.apiVersion < VK_API_VERSION_1_1) {
        missing = "Vulkan 1.1+";
        return false;
    }
    if (caps.depth_format == VK_FORMAT_UNDEFINED) {
        missing = "sampled depth+stencil format (D32S8 or D24S8)";
        return false;
    }
    return true;
#else
    if (p.apiVersion < VK_API_VERSION_1_3) {
        missing = "Vulkan 1.3";
        return false;
    }
    if (!caps.has_push_descriptor) {
        missing = VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME;
        return false;
    }
    if (!caps.has_bc_textures || !caps.has_independent_blend || !caps.has_clip_distance ||
        !caps.has_timeline_semaphore || !caps.has_dynamic_rendering || !caps.has_sync2) {
        missing = "BC textures, independent blending, clip distances or Vulkan 1.3 features";
        return false;
    }
    if (caps.depth_format != kVulkanDepthFormat) {
        missing = "a sampled D32 S8 depth";
        return false;
    }
    const VkPhysicalDeviceLimits& l = p.limits;
    bool limits = l.maxPerStageDescriptorSampledImages >= kMinSampledImages &&
                  l.maxPerStageDescriptorSamplers >= kMinSamplers &&
                  l.maxDescriptorSetUniformBuffersDynamic >= kMinDynamicBuffers &&
                  l.maxColorAttachments >= kMinColorAttachments && l.maxVertexOutputComponents >= kMinStageComponents &&
                  l.maxFragmentInputComponents >= kMinStageComponents;
    if (!limits) {
        missing = "descriptor, attachment or interpolator limits";
        return false;
    }
    return true;
#endif
}

int VulkanDeviceRank(VkPhysicalDeviceType t) {
    switch (t) {
        case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: return 3;
        case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return 2;
        case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: return 1;
        default: return 0;
    }
}

}  // namespace gpu
