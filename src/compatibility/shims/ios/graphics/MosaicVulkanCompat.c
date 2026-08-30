/*
 * Mosaic — Vulkan compatibility loader.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: thin Vulkan loader ABI forwarding to an optional MoltenVK backend.
 * MoltenVK owns Vulkan semantics and Metal translation; Mosaic supplies loader
 * identity, bounded dispatch ownership and integration with Metal presentation.
 * Changelog:
 * - 2026-08-30: retain bounded instance/device/queue ownership for proc-address dispatch.
 * - 2026-08-30: add Metal surface and common swapchain WSI forwarding.
 * - 2026-08-30: initial MoltenVK-backed global/instance/device dispatch surface.
 */

#include <mosaic/graphics/GraphicsBackendC.h>

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef int32_t MosaicVkResult;
typedef uint32_t MosaicVkFlags;
typedef uint32_t MosaicVkBool32;
typedef uint64_t MosaicVkDeviceSize;
typedef void* MosaicVkInstance;
typedef void* MosaicVkPhysicalDevice;
typedef void* MosaicVkDevice;
typedef void* MosaicVkQueue;
typedef void* MosaicVkCommandBuffer;
typedef uint64_t MosaicVkSurface;
typedef uint64_t MosaicVkSwapchain;
typedef uint64_t MosaicVkSemaphore;
typedef uint64_t MosaicVkFence;
typedef void (*MosaicPFN_vkVoidFunction)(void);

enum {
    MosaicVKSuccess = 0,
    MosaicVKIncomplete = 5,
    MosaicVKErrorInitializationFailed = -3,
};

typedef MosaicPFN_vkVoidFunction (*MosaicPFN_vkGetInstanceProcAddr)(MosaicVkInstance,
                                                                    const char*);
typedef MosaicPFN_vkVoidFunction (*MosaicPFN_vkGetDeviceProcAddr)(MosaicVkDevice,
                                                                  const char*);

enum {
    MosaicVulkanMaximumPhysicalDevices = 64,
    MosaicVulkanMaximumDevices = 64,
    MosaicVulkanMaximumQueues = 256,
};

typedef struct MosaicVulkanPhysicalBinding {
    MosaicVkPhysicalDevice physicalDevice;
    MosaicVkInstance instance;
} MosaicVulkanPhysicalBinding;

typedef struct MosaicVulkanDeviceBinding {
    MosaicVkDevice device;
    MosaicVkInstance instance;
} MosaicVulkanDeviceBinding;

typedef struct MosaicVulkanQueueBinding {
    MosaicVkQueue queue;
    MosaicVkDevice device;
} MosaicVulkanQueueBinding;

static pthread_mutex_t MosaicVulkanBindingLock = PTHREAD_MUTEX_INITIALIZER;
static MosaicVulkanPhysicalBinding MosaicVulkanPhysicalBindings[MosaicVulkanMaximumPhysicalDevices];
static MosaicVulkanDeviceBinding MosaicVulkanDeviceBindings[MosaicVulkanMaximumDevices];
static MosaicVulkanQueueBinding MosaicVulkanQueueBindings[MosaicVulkanMaximumQueues];

static void* MosaicVulkanDirect(const char* name) {
    if (name == NULL || name[0] == '\0') return NULL;
    return MOSAICGraphicsResolveBackendSymbol(MOSAICGraphicsBackendMoltenVK, name);
}

static MosaicPFN_vkGetInstanceProcAddr MosaicVulkanGIPA(void) {
    return (MosaicPFN_vkGetInstanceProcAddr)MosaicVulkanDirect("vkGetInstanceProcAddr");
}

static MosaicPFN_vkVoidFunction MosaicVulkanResolve(MosaicVkInstance instance,
                                                     const char* name) {
    void* direct = MosaicVulkanDirect(name);
    if (direct != NULL) return (MosaicPFN_vkVoidFunction)direct;
    MosaicPFN_vkGetInstanceProcAddr gipa = MosaicVulkanGIPA();
    return gipa != NULL ? gipa(instance, name) : NULL;
}

static void MosaicVulkanLogUnavailable(const char* symbol) {
    static uint32_t logged = 0;
    if (logged >= 32) return;
    ++logged;
    fprintf(stderr, "[MosaicVulkan] MoltenVK entry point unavailable: %s\n",
            symbol != NULL ? symbol : "<null>");
    fflush(stderr);
}

static void MosaicVulkanBindPhysical(MosaicVkPhysicalDevice physicalDevice,
                                     MosaicVkInstance instance) {
    if (physicalDevice == NULL || instance == NULL) return;
    pthread_mutex_lock(&MosaicVulkanBindingLock);
    size_t empty = MosaicVulkanMaximumPhysicalDevices;
    for (size_t index = 0; index < MosaicVulkanMaximumPhysicalDevices; ++index) {
        if (MosaicVulkanPhysicalBindings[index].physicalDevice == physicalDevice) {
            MosaicVulkanPhysicalBindings[index].instance = instance;
            pthread_mutex_unlock(&MosaicVulkanBindingLock);
            return;
        }
        if (empty == MosaicVulkanMaximumPhysicalDevices &&
            MosaicVulkanPhysicalBindings[index].physicalDevice == NULL) empty = index;
    }
    if (empty < MosaicVulkanMaximumPhysicalDevices) {
        MosaicVulkanPhysicalBindings[empty].physicalDevice = physicalDevice;
        MosaicVulkanPhysicalBindings[empty].instance = instance;
    }
    pthread_mutex_unlock(&MosaicVulkanBindingLock);
}

static MosaicVkInstance MosaicVulkanInstanceForPhysical(MosaicVkPhysicalDevice physicalDevice) {
    MosaicVkInstance instance = NULL;
    pthread_mutex_lock(&MosaicVulkanBindingLock);
    for (size_t index = 0; index < MosaicVulkanMaximumPhysicalDevices; ++index) {
        if (MosaicVulkanPhysicalBindings[index].physicalDevice == physicalDevice) {
            instance = MosaicVulkanPhysicalBindings[index].instance;
            break;
        }
    }
    pthread_mutex_unlock(&MosaicVulkanBindingLock);
    return instance;
}

static void MosaicVulkanBindDevice(MosaicVkDevice device, MosaicVkInstance instance) {
    if (device == NULL || instance == NULL) return;
    pthread_mutex_lock(&MosaicVulkanBindingLock);
    size_t empty = MosaicVulkanMaximumDevices;
    for (size_t index = 0; index < MosaicVulkanMaximumDevices; ++index) {
        if (MosaicVulkanDeviceBindings[index].device == device) {
            MosaicVulkanDeviceBindings[index].instance = instance;
            pthread_mutex_unlock(&MosaicVulkanBindingLock);
            return;
        }
        if (empty == MosaicVulkanMaximumDevices && MosaicVulkanDeviceBindings[index].device == NULL) {
            empty = index;
        }
    }
    if (empty < MosaicVulkanMaximumDevices) {
        MosaicVulkanDeviceBindings[empty].device = device;
        MosaicVulkanDeviceBindings[empty].instance = instance;
    }
    pthread_mutex_unlock(&MosaicVulkanBindingLock);
}

static MosaicVkInstance MosaicVulkanInstanceForDevice(MosaicVkDevice device) {
    MosaicVkInstance instance = NULL;
    pthread_mutex_lock(&MosaicVulkanBindingLock);
    for (size_t index = 0; index < MosaicVulkanMaximumDevices; ++index) {
        if (MosaicVulkanDeviceBindings[index].device == device) {
            instance = MosaicVulkanDeviceBindings[index].instance;
            break;
        }
    }
    pthread_mutex_unlock(&MosaicVulkanBindingLock);
    return instance;
}

static void MosaicVulkanBindQueue(MosaicVkQueue queue, MosaicVkDevice device) {
    if (queue == NULL || device == NULL) return;
    pthread_mutex_lock(&MosaicVulkanBindingLock);
    size_t empty = MosaicVulkanMaximumQueues;
    for (size_t index = 0; index < MosaicVulkanMaximumQueues; ++index) {
        if (MosaicVulkanQueueBindings[index].queue == queue) {
            MosaicVulkanQueueBindings[index].device = device;
            pthread_mutex_unlock(&MosaicVulkanBindingLock);
            return;
        }
        if (empty == MosaicVulkanMaximumQueues && MosaicVulkanQueueBindings[index].queue == NULL) {
            empty = index;
        }
    }
    if (empty < MosaicVulkanMaximumQueues) {
        MosaicVulkanQueueBindings[empty].queue = queue;
        MosaicVulkanQueueBindings[empty].device = device;
    }
    pthread_mutex_unlock(&MosaicVulkanBindingLock);
}

static MosaicVkDevice MosaicVulkanDeviceForQueue(MosaicVkQueue queue) {
    MosaicVkDevice device = NULL;
    pthread_mutex_lock(&MosaicVulkanBindingLock);
    for (size_t index = 0; index < MosaicVulkanMaximumQueues; ++index) {
        if (MosaicVulkanQueueBindings[index].queue == queue) {
            device = MosaicVulkanQueueBindings[index].device;
            break;
        }
    }
    pthread_mutex_unlock(&MosaicVulkanBindingLock);
    return device;
}

static void MosaicVulkanForgetDevice(MosaicVkDevice device) {
    pthread_mutex_lock(&MosaicVulkanBindingLock);
    for (size_t index = 0; index < MosaicVulkanMaximumQueues; ++index) {
        if (MosaicVulkanQueueBindings[index].device == device) {
            MosaicVulkanQueueBindings[index].queue = NULL;
            MosaicVulkanQueueBindings[index].device = NULL;
        }
    }
    for (size_t index = 0; index < MosaicVulkanMaximumDevices; ++index) {
        if (MosaicVulkanDeviceBindings[index].device == device) {
            MosaicVulkanDeviceBindings[index].device = NULL;
            MosaicVulkanDeviceBindings[index].instance = NULL;
        }
    }
    pthread_mutex_unlock(&MosaicVulkanBindingLock);
}

static void MosaicVulkanForgetInstance(MosaicVkInstance instance) {
    pthread_mutex_lock(&MosaicVulkanBindingLock);
    for (size_t index = 0; index < MosaicVulkanMaximumPhysicalDevices; ++index) {
        if (MosaicVulkanPhysicalBindings[index].instance == instance) {
            MosaicVulkanPhysicalBindings[index].physicalDevice = NULL;
            MosaicVulkanPhysicalBindings[index].instance = NULL;
        }
    }
    for (size_t index = 0; index < MosaicVulkanMaximumDevices; ++index) {
        if (MosaicVulkanDeviceBindings[index].instance == instance) {
            MosaicVkDevice device = MosaicVulkanDeviceBindings[index].device;
            MosaicVulkanDeviceBindings[index].device = NULL;
            MosaicVulkanDeviceBindings[index].instance = NULL;
            for (size_t queueIndex = 0; queueIndex < MosaicVulkanMaximumQueues; ++queueIndex) {
                if (MosaicVulkanQueueBindings[queueIndex].device == device) {
                    MosaicVulkanQueueBindings[queueIndex].queue = NULL;
                    MosaicVulkanQueueBindings[queueIndex].device = NULL;
                }
            }
        }
    }
    pthread_mutex_unlock(&MosaicVulkanBindingLock);
}

static MosaicPFN_vkVoidFunction MosaicVulkanResolvePhysical(MosaicVkPhysicalDevice physicalDevice,
                                                            const char* name) {
    return MosaicVulkanResolve(MosaicVulkanInstanceForPhysical(physicalDevice), name);
}

static MosaicPFN_vkGetDeviceProcAddr MosaicVulkanGDPA(MosaicVkDevice device) {
    void* direct = MosaicVulkanDirect("vkGetDeviceProcAddr");
    if (direct != NULL) return (MosaicPFN_vkGetDeviceProcAddr)direct;
    MosaicVkInstance instance = MosaicVulkanInstanceForDevice(device);
    return (MosaicPFN_vkGetDeviceProcAddr)MosaicVulkanResolve(instance, "vkGetDeviceProcAddr");
}

static MosaicPFN_vkVoidFunction MosaicVulkanResolveDevice(MosaicVkDevice device,
                                                          const char* name) {
    MosaicPFN_vkGetDeviceProcAddr gdpa = MosaicVulkanGDPA(device);
    return gdpa != NULL ? gdpa(device, name) : NULL;
}

#define MOSAIC_VK_RESOLVE_TYPED(instance, name, type) \
    ((type)MosaicVulkanResolve((instance), (name)))
#define MOSAIC_VK_RESOLVE_PHYSICAL(physical, name, type) \
    ((type)MosaicVulkanResolvePhysical((physical), (name)))
#define MOSAIC_VK_RESOLVE_DEVICE(device, name, type) \
    ((type)MosaicVulkanResolveDevice((device), (name)))

__attribute__((visibility("default")))
MosaicPFN_vkVoidFunction vkGetInstanceProcAddr(MosaicVkInstance instance, const char* name) {
    if (name == NULL || name[0] == '\0') return NULL;
    MosaicPFN_vkGetInstanceProcAddr gipa = MosaicVulkanGIPA();
    if (gipa == NULL) {
        MosaicVulkanLogUnavailable("vkGetInstanceProcAddr");
        return NULL;
    }
    return gipa(instance, name);
}

__attribute__((visibility("default")))
MosaicPFN_vkVoidFunction vkGetDeviceProcAddr(MosaicVkDevice device, const char* name) {
    if (device == NULL || name == NULL || name[0] == '\0') return NULL;
    MosaicPFN_vkGetDeviceProcAddr gdpa = MosaicVulkanGDPA(device);
    return gdpa != NULL ? gdpa(device, name) : NULL;
}

__attribute__((visibility("default")))
MosaicVkResult vkCreateInstance(const void* createInfo,
                                const void* allocator,
                                MosaicVkInstance* instance) {
    typedef MosaicVkResult (*Proc)(const void*, const void*, MosaicVkInstance*);
    Proc proc = MOSAIC_VK_RESOLVE_TYPED(NULL, "vkCreateInstance", Proc);
    if (proc == NULL) {
        MosaicVulkanLogUnavailable("vkCreateInstance");
        if (instance != NULL) *instance = NULL;
        return MosaicVKErrorInitializationFailed;
    }
    return proc(createInfo, allocator, instance);
}

__attribute__((visibility("default")))
void vkDestroyInstance(MosaicVkInstance instance, const void* allocator) {
    typedef void (*Proc)(MosaicVkInstance, const void*);
    Proc proc = MOSAIC_VK_RESOLVE_TYPED(instance, "vkDestroyInstance", Proc);
    if (proc != NULL) proc(instance, allocator);
    MosaicVulkanForgetInstance(instance);
}

__attribute__((visibility("default")))
MosaicVkResult vkEnumerateInstanceExtensionProperties(const char* layerName,
                                                       uint32_t* count,
                                                       void* properties) {
    typedef MosaicVkResult (*Proc)(const char*, uint32_t*, void*);
    Proc proc = MOSAIC_VK_RESOLVE_TYPED(NULL, "vkEnumerateInstanceExtensionProperties", Proc);
    return proc != NULL ? proc(layerName, count, properties) : MosaicVKErrorInitializationFailed;
}

__attribute__((visibility("default")))
MosaicVkResult vkEnumerateInstanceLayerProperties(uint32_t* count, void* properties) {
    typedef MosaicVkResult (*Proc)(uint32_t*, void*);
    Proc proc = MOSAIC_VK_RESOLVE_TYPED(NULL, "vkEnumerateInstanceLayerProperties", Proc);
    return proc != NULL ? proc(count, properties) : MosaicVKErrorInitializationFailed;
}

__attribute__((visibility("default")))
MosaicVkResult vkEnumerateInstanceVersion(uint32_t* apiVersion) {
    typedef MosaicVkResult (*Proc)(uint32_t*);
    Proc proc = MOSAIC_VK_RESOLVE_TYPED(NULL, "vkEnumerateInstanceVersion", Proc);
    if (proc == NULL) {
        if (apiVersion != NULL) *apiVersion = (1u << 22u);
        return MosaicVKSuccess;
    }
    return proc(apiVersion);
}

__attribute__((visibility("default")))
MosaicVkResult vkEnumeratePhysicalDevices(MosaicVkInstance instance,
                                           uint32_t* count,
                                           MosaicVkPhysicalDevice* devices) {
    typedef MosaicVkResult (*Proc)(MosaicVkInstance, uint32_t*, MosaicVkPhysicalDevice*);
    Proc proc = MOSAIC_VK_RESOLVE_TYPED(instance, "vkEnumeratePhysicalDevices", Proc);
    if (proc == NULL) return MosaicVKErrorInitializationFailed;
    MosaicVkResult result = proc(instance, count, devices);
    if ((result == MosaicVKSuccess || result == MosaicVKIncomplete) &&
        count != NULL && devices != NULL) {
        const uint32_t boundedCount = *count < MosaicVulkanMaximumPhysicalDevices
            ? *count : MosaicVulkanMaximumPhysicalDevices;
        for (uint32_t index = 0; index < boundedCount; ++index) {
            MosaicVulkanBindPhysical(devices[index], instance);
        }
    }
    return result;
}

__attribute__((visibility("default")))
void vkGetPhysicalDeviceFeatures(MosaicVkPhysicalDevice physicalDevice, void* features) {
    typedef void (*Proc)(MosaicVkPhysicalDevice, void*);
    Proc proc = MOSAIC_VK_RESOLVE_PHYSICAL(physicalDevice, "vkGetPhysicalDeviceFeatures", Proc);
    if (proc != NULL) proc(physicalDevice, features);
}

__attribute__((visibility("default")))
void vkGetPhysicalDeviceFeatures2(MosaicVkPhysicalDevice physicalDevice, void* features) {
    typedef void (*Proc)(MosaicVkPhysicalDevice, void*);
    Proc proc = MOSAIC_VK_RESOLVE_PHYSICAL(physicalDevice, "vkGetPhysicalDeviceFeatures2", Proc);
    if (proc != NULL) proc(physicalDevice, features);
}

__attribute__((visibility("default")))
void vkGetPhysicalDeviceProperties(MosaicVkPhysicalDevice physicalDevice, void* properties) {
    typedef void (*Proc)(MosaicVkPhysicalDevice, void*);
    Proc proc = MOSAIC_VK_RESOLVE_PHYSICAL(physicalDevice, "vkGetPhysicalDeviceProperties", Proc);
    if (proc != NULL) proc(physicalDevice, properties);
}

__attribute__((visibility("default")))
void vkGetPhysicalDeviceProperties2(MosaicVkPhysicalDevice physicalDevice, void* properties) {
    typedef void (*Proc)(MosaicVkPhysicalDevice, void*);
    Proc proc = MOSAIC_VK_RESOLVE_PHYSICAL(physicalDevice, "vkGetPhysicalDeviceProperties2", Proc);
    if (proc != NULL) proc(physicalDevice, properties);
}

__attribute__((visibility("default")))
void vkGetPhysicalDeviceMemoryProperties(MosaicVkPhysicalDevice physicalDevice,
                                         void* properties) {
    typedef void (*Proc)(MosaicVkPhysicalDevice, void*);
    Proc proc = MOSAIC_VK_RESOLVE_PHYSICAL(physicalDevice, "vkGetPhysicalDeviceMemoryProperties", Proc);
    if (proc != NULL) proc(physicalDevice, properties);
}

__attribute__((visibility("default")))
void vkGetPhysicalDeviceMemoryProperties2(MosaicVkPhysicalDevice physicalDevice,
                                          void* properties) {
    typedef void (*Proc)(MosaicVkPhysicalDevice, void*);
    Proc proc = MOSAIC_VK_RESOLVE_PHYSICAL(physicalDevice, "vkGetPhysicalDeviceMemoryProperties2", Proc);
    if (proc != NULL) proc(physicalDevice, properties);
}

__attribute__((visibility("default")))
void vkGetPhysicalDeviceQueueFamilyProperties(MosaicVkPhysicalDevice physicalDevice,
                                              uint32_t* count,
                                              void* properties) {
    typedef void (*Proc)(MosaicVkPhysicalDevice, uint32_t*, void*);
    Proc proc = MOSAIC_VK_RESOLVE_PHYSICAL(
        physicalDevice, "vkGetPhysicalDeviceQueueFamilyProperties", Proc);
    if (proc != NULL) proc(physicalDevice, count, properties);
}

__attribute__((visibility("default")))
void vkGetPhysicalDeviceQueueFamilyProperties2(MosaicVkPhysicalDevice physicalDevice,
                                               uint32_t* count,
                                               void* properties) {
    typedef void (*Proc)(MosaicVkPhysicalDevice, uint32_t*, void*);
    Proc proc = MOSAIC_VK_RESOLVE_PHYSICAL(
        physicalDevice, "vkGetPhysicalDeviceQueueFamilyProperties2", Proc);
    if (proc != NULL) proc(physicalDevice, count, properties);
}

__attribute__((visibility("default")))
MosaicVkResult vkEnumerateDeviceExtensionProperties(MosaicVkPhysicalDevice physicalDevice,
                                                     const char* layerName,
                                                     uint32_t* count,
                                                     void* properties) {
    typedef MosaicVkResult (*Proc)(MosaicVkPhysicalDevice, const char*, uint32_t*, void*);
    Proc proc = MOSAIC_VK_RESOLVE_PHYSICAL(
        physicalDevice, "vkEnumerateDeviceExtensionProperties", Proc);
    return proc != NULL
        ? proc(physicalDevice, layerName, count, properties)
        : MosaicVKErrorInitializationFailed;
}

__attribute__((visibility("default")))
MosaicVkResult vkCreateDevice(MosaicVkPhysicalDevice physicalDevice,
                              const void* createInfo,
                              const void* allocator,
                              MosaicVkDevice* device) {
    typedef MosaicVkResult (*Proc)(MosaicVkPhysicalDevice, const void*, const void*, MosaicVkDevice*);
    MosaicVkInstance instance = MosaicVulkanInstanceForPhysical(physicalDevice);
    Proc proc = MOSAIC_VK_RESOLVE_TYPED(instance, "vkCreateDevice", Proc);
    if (proc == NULL) {
        if (device != NULL) *device = NULL;
        return MosaicVKErrorInitializationFailed;
    }
    MosaicVkResult result = proc(physicalDevice, createInfo, allocator, device);
    if (result == MosaicVKSuccess && device != NULL && *device != NULL) {
        MosaicVulkanBindDevice(*device, instance);
    }
    return result;
}

__attribute__((visibility("default")))
void vkDestroyDevice(MosaicVkDevice device, const void* allocator) {
    typedef void (*Proc)(MosaicVkDevice, const void*);
    Proc proc = MOSAIC_VK_RESOLVE_DEVICE(device, "vkDestroyDevice", Proc);
    if (proc != NULL) proc(device, allocator);
    MosaicVulkanForgetDevice(device);
}

__attribute__((visibility("default")))
void vkGetDeviceQueue(MosaicVkDevice device,
                      uint32_t queueFamilyIndex,
                      uint32_t queueIndex,
                      MosaicVkQueue* queue) {
    typedef void (*Proc)(MosaicVkDevice, uint32_t, uint32_t, MosaicVkQueue*);
    Proc proc = MOSAIC_VK_RESOLVE_DEVICE(device, "vkGetDeviceQueue", Proc);
    if (proc != NULL) {
        proc(device, queueFamilyIndex, queueIndex, queue);
        if (queue != NULL && *queue != NULL) MosaicVulkanBindQueue(*queue, device);
    } else if (queue != NULL) {
        *queue = NULL;
    }
}

__attribute__((visibility("default")))
MosaicVkResult vkDeviceWaitIdle(MosaicVkDevice device) {
    typedef MosaicVkResult (*Proc)(MosaicVkDevice);
    Proc proc = MOSAIC_VK_RESOLVE_DEVICE(device, "vkDeviceWaitIdle", Proc);
    return proc != NULL ? proc(device) : MosaicVKErrorInitializationFailed;
}

__attribute__((visibility("default")))
MosaicVkResult vkQueueWaitIdle(MosaicVkQueue queue) {
    typedef MosaicVkResult (*Proc)(MosaicVkQueue);
    MosaicVkDevice device = MosaicVulkanDeviceForQueue(queue);
    Proc proc = MOSAIC_VK_RESOLVE_DEVICE(device, "vkQueueWaitIdle", Proc);
    return proc != NULL ? proc(queue) : MosaicVKErrorInitializationFailed;
}

__attribute__((visibility("default")))
MosaicVkResult vkQueueSubmit(MosaicVkQueue queue,
                             uint32_t submitCount,
                             const void* submits,
                             MosaicVkFence fence) {
    typedef MosaicVkResult (*Proc)(MosaicVkQueue, uint32_t, const void*, MosaicVkFence);
    MosaicVkDevice device = MosaicVulkanDeviceForQueue(queue);
    Proc proc = MOSAIC_VK_RESOLVE_DEVICE(device, "vkQueueSubmit", Proc);
    return proc != NULL
        ? proc(queue, submitCount, submits, fence)
        : MosaicVKErrorInitializationFailed;
}

__attribute__((visibility("default")))
MosaicVkResult vkCreateMetalSurfaceEXT(MosaicVkInstance instance,
                                       const void* createInfo,
                                       const void* allocator,
                                       MosaicVkSurface* surface) {
    typedef MosaicVkResult (*Proc)(MosaicVkInstance, const void*, const void*, MosaicVkSurface*);
    Proc proc = MOSAIC_VK_RESOLVE_TYPED(instance, "vkCreateMetalSurfaceEXT", Proc);
    if (proc == NULL) {
        if (surface != NULL) *surface = 0;
        return MosaicVKErrorInitializationFailed;
    }
    return proc(instance, createInfo, allocator, surface);
}

__attribute__((visibility("default")))
void vkDestroySurfaceKHR(MosaicVkInstance instance,
                         MosaicVkSurface surface,
                         const void* allocator) {
    typedef void (*Proc)(MosaicVkInstance, MosaicVkSurface, const void*);
    Proc proc = MOSAIC_VK_RESOLVE_TYPED(instance, "vkDestroySurfaceKHR", Proc);
    if (proc != NULL) proc(instance, surface, allocator);
}

__attribute__((visibility("default")))
MosaicVkResult vkGetPhysicalDeviceSurfaceSupportKHR(MosaicVkPhysicalDevice physicalDevice,
                                                     uint32_t queueFamilyIndex,
                                                     MosaicVkSurface surface,
                                                     MosaicVkBool32* supported) {
    typedef MosaicVkResult (*Proc)(MosaicVkPhysicalDevice, uint32_t, MosaicVkSurface, MosaicVkBool32*);
    Proc proc = MOSAIC_VK_RESOLVE_PHYSICAL(
        physicalDevice, "vkGetPhysicalDeviceSurfaceSupportKHR", Proc);
    return proc != NULL
        ? proc(physicalDevice, queueFamilyIndex, surface, supported)
        : MosaicVKErrorInitializationFailed;
}

__attribute__((visibility("default")))
MosaicVkResult vkGetPhysicalDeviceSurfaceCapabilitiesKHR(MosaicVkPhysicalDevice physicalDevice,
                                                          MosaicVkSurface surface,
                                                          void* capabilities) {
    typedef MosaicVkResult (*Proc)(MosaicVkPhysicalDevice, MosaicVkSurface, void*);
    Proc proc = MOSAIC_VK_RESOLVE_PHYSICAL(
        physicalDevice, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR", Proc);
    return proc != NULL
        ? proc(physicalDevice, surface, capabilities)
        : MosaicVKErrorInitializationFailed;
}

__attribute__((visibility("default")))
MosaicVkResult vkGetPhysicalDeviceSurfaceFormatsKHR(MosaicVkPhysicalDevice physicalDevice,
                                                     MosaicVkSurface surface,
                                                     uint32_t* count,
                                                     void* formats) {
    typedef MosaicVkResult (*Proc)(MosaicVkPhysicalDevice, MosaicVkSurface, uint32_t*, void*);
    Proc proc = MOSAIC_VK_RESOLVE_PHYSICAL(
        physicalDevice, "vkGetPhysicalDeviceSurfaceFormatsKHR", Proc);
    return proc != NULL
        ? proc(physicalDevice, surface, count, formats)
        : MosaicVKErrorInitializationFailed;
}

__attribute__((visibility("default")))
MosaicVkResult vkGetPhysicalDeviceSurfacePresentModesKHR(MosaicVkPhysicalDevice physicalDevice,
                                                          MosaicVkSurface surface,
                                                          uint32_t* count,
                                                          uint32_t* modes) {
    typedef MosaicVkResult (*Proc)(MosaicVkPhysicalDevice, MosaicVkSurface, uint32_t*, uint32_t*);
    Proc proc = MOSAIC_VK_RESOLVE_PHYSICAL(
        physicalDevice, "vkGetPhysicalDeviceSurfacePresentModesKHR", Proc);
    return proc != NULL
        ? proc(physicalDevice, surface, count, modes)
        : MosaicVKErrorInitializationFailed;
}

__attribute__((visibility("default")))
MosaicVkResult vkCreateSwapchainKHR(MosaicVkDevice device,
                                    const void* createInfo,
                                    const void* allocator,
                                    MosaicVkSwapchain* swapchain) {
    typedef MosaicVkResult (*Proc)(MosaicVkDevice, const void*, const void*, MosaicVkSwapchain*);
    Proc proc = MOSAIC_VK_RESOLVE_DEVICE(device, "vkCreateSwapchainKHR", Proc);
    if (proc == NULL) {
        if (swapchain != NULL) *swapchain = 0;
        return MosaicVKErrorInitializationFailed;
    }
    return proc(device, createInfo, allocator, swapchain);
}

__attribute__((visibility("default")))
void vkDestroySwapchainKHR(MosaicVkDevice device,
                           MosaicVkSwapchain swapchain,
                           const void* allocator) {
    typedef void (*Proc)(MosaicVkDevice, MosaicVkSwapchain, const void*);
    Proc proc = MOSAIC_VK_RESOLVE_DEVICE(device, "vkDestroySwapchainKHR", Proc);
    if (proc != NULL) proc(device, swapchain, allocator);
}

__attribute__((visibility("default")))
MosaicVkResult vkGetSwapchainImagesKHR(MosaicVkDevice device,
                                       MosaicVkSwapchain swapchain,
                                       uint32_t* count,
                                       uint64_t* images) {
    typedef MosaicVkResult (*Proc)(MosaicVkDevice, MosaicVkSwapchain, uint32_t*, uint64_t*);
    Proc proc = MOSAIC_VK_RESOLVE_DEVICE(device, "vkGetSwapchainImagesKHR", Proc);
    return proc != NULL
        ? proc(device, swapchain, count, images)
        : MosaicVKErrorInitializationFailed;
}

__attribute__((visibility("default")))
MosaicVkResult vkAcquireNextImageKHR(MosaicVkDevice device,
                                     MosaicVkSwapchain swapchain,
                                     uint64_t timeout,
                                     MosaicVkSemaphore semaphore,
                                     MosaicVkFence fence,
                                     uint32_t* imageIndex) {
    typedef MosaicVkResult (*Proc)(MosaicVkDevice, MosaicVkSwapchain, uint64_t,
                                   MosaicVkSemaphore, MosaicVkFence, uint32_t*);
    Proc proc = MOSAIC_VK_RESOLVE_DEVICE(device, "vkAcquireNextImageKHR", Proc);
    return proc != NULL
        ? proc(device, swapchain, timeout, semaphore, fence, imageIndex)
        : MosaicVKErrorInitializationFailed;
}

__attribute__((visibility("default")))
MosaicVkResult vkQueuePresentKHR(MosaicVkQueue queue, const void* presentInfo) {
    typedef MosaicVkResult (*Proc)(MosaicVkQueue, const void*);
    MosaicVkDevice device = MosaicVulkanDeviceForQueue(queue);
    Proc proc = MOSAIC_VK_RESOLVE_DEVICE(device, "vkQueuePresentKHR", Proc);
    return proc != NULL ? proc(queue, presentInfo) : MosaicVKErrorInitializationFailed;
}

#undef MOSAIC_VK_RESOLVE_TYPED
#undef MOSAIC_VK_RESOLVE_PHYSICAL
#undef MOSAIC_VK_RESOLVE_DEVICE
