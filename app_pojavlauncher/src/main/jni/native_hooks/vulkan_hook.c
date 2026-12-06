//
// Vulkan pre-rotation workaround for Minecraft 26.3+ (RenderPearl Vulkan backend).
//
// Minecraft passes VkSurfaceCapabilitiesKHR.currentTransform straight into
// VkSwapchainCreateInfoKHR.preTransform. On Android, a landscape window on a
// portrait-native phone reports ROTATE_90/270 there, which tells the compositor
// "the app already rotated the image" - but Minecraft renders unrotated, so the
// game shows up turned by 90 degrees. Forcing IDENTITY makes the compositor do
// the rotation instead.
//
// The hook sits in the vkGetInstanceProcAddr chain. The SAME wrapper pointer is
// handed to every caller (SDL and LWJGL), so Minecraft's
// "vkGetInstanceProcAddr mismatch" check keeps passing.
//
// Disable with the env var AMETHYST_VK_KEEP_PRETRANSFORM=1 (custom_env.txt).
//

#include <vulkan/vulkan.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include "log.h"

static PFN_vkGetInstanceProcAddr real_vkGetInstanceProcAddr = NULL;
static PFN_vkGetDeviceProcAddr real_vkGetDeviceProcAddr = NULL;
static PFN_vkCreateSwapchainKHR real_vkCreateSwapchainKHR = NULL;
static pthread_mutex_t vk_hook_mutex = PTHREAD_MUTEX_INITIALIZER;

static int hook_enabled(void) {
    const char *v = getenv("AMETHYST_VK_KEEP_PRETRANSFORM");
    return !(v && strcmp(v, "1") == 0);
}

static VKAPI_ATTR VkResult VKAPI_CALL hooked_vkCreateSwapchainKHR(
        VkDevice device, const VkSwapchainCreateInfoKHR *pCreateInfo,
        const VkAllocationCallbacks *pAllocator, VkSwapchainKHR *pSwapchain) {
    if (pCreateInfo && pCreateInfo->preTransform != VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR) {
        VkSwapchainCreateInfoKHR fixed = *pCreateInfo;
        LOGI("Amethyst-Android: forcing swapchain preTransform 0x%x -> IDENTITY (%ux%u)",
             (unsigned) fixed.preTransform, fixed.imageExtent.width, fixed.imageExtent.height);
        fixed.preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
        return real_vkCreateSwapchainKHR(device, &fixed, pAllocator, pSwapchain);
    }
    return real_vkCreateSwapchainKHR(device, pCreateInfo, pAllocator, pSwapchain);
}

static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL hooked_vkGetDeviceProcAddr(
        VkDevice device, const char *pName) {
    PFN_vkVoidFunction f = real_vkGetDeviceProcAddr(device, pName);
    if (f && pName && strcmp(pName, "vkCreateSwapchainKHR") == 0) {
        real_vkCreateSwapchainKHR = (PFN_vkCreateSwapchainKHR) f;
        return (PFN_vkVoidFunction) hooked_vkCreateSwapchainKHR;
    }
    return f;
}

static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL hooked_vkGetInstanceProcAddr(
        VkInstance instance, const char *pName) {
    PFN_vkVoidFunction f = real_vkGetInstanceProcAddr(instance, pName);
    if (!f || !pName) return f;
    if (strcmp(pName, "vkGetInstanceProcAddr") == 0)
        return (PFN_vkVoidFunction) hooked_vkGetInstanceProcAddr;
    if (strcmp(pName, "vkGetDeviceProcAddr") == 0) {
        real_vkGetDeviceProcAddr = (PFN_vkGetDeviceProcAddr) f;
        return (PFN_vkVoidFunction) hooked_vkGetDeviceProcAddr;
    }
    if (strcmp(pName, "vkCreateSwapchainKHR") == 0) {
        real_vkCreateSwapchainKHR = (PFN_vkCreateSwapchainKHR) f;
        return (PFN_vkVoidFunction) hooked_vkCreateSwapchainKHR;
    }
    return f;
}

// Called from custom_dlsym for every dlsym(..., "vkGetInstanceProcAddr").
// Returns the wrapper (always the same pointer) or the original if disabled.
void *vulkan_hook_wrap_gipa(void *real) {
    if (real == NULL || !hook_enabled()) return real;
    if (real == (void *) hooked_vkGetInstanceProcAddr) return real;
    pthread_mutex_lock(&vk_hook_mutex);
    if (real_vkGetInstanceProcAddr == NULL) {
        real_vkGetInstanceProcAddr = (PFN_vkGetInstanceProcAddr) real;
        LOGI("Amethyst-Android: Vulkan pre-rotation hook installed (gipa %p)", real);
    } else if ((void *) real_vkGetInstanceProcAddr != real) {
        // A second, different Vulkan loader (e.g. Turnip in its own namespace).
        // Don't mix them up - hand back the original untouched.
        pthread_mutex_unlock(&vk_hook_mutex);
        return real;
    }
    pthread_mutex_unlock(&vk_hook_mutex);
    return (void *) hooked_vkGetInstanceProcAddr;
}
