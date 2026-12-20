#include "gpu/vulkan_api.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <vector>

#include "app/app.h"
#include "core/diag.h"
#ifndef _WIN32
#include <dlfcn.h>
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
    static void* dll = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
    if (!dll) dll = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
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

const char* LoadDeviceFunctions(VkDevice device) {
    const char* missing = nullptr;
#define VK_LOAD_DEVICE(name)                                                  \
    name = reinterpret_cast<PFN_##name>(vkGetDeviceProcAddr(device, #name)); \
    if (!name && !missing) missing = #name;
    VK_DEVICE_FUNCTIONS(VK_LOAD_DEVICE)
#undef VK_LOAD_DEVICE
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
