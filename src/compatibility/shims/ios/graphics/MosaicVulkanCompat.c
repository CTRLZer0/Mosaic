/*
 * Mosaic — Vulkan compatibility loader.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: thin Vulkan loader ABI forwarding to an optional MoltenVK backend.
 * MoltenVK owns Vulkan semantics and Metal translation; Mosaic only supplies
 * loader identity, bounded resolution and integration with its presentation path.
 * Changelog:
 * - 2026-08-30: initial MoltenVK-backed global/instance/device dispatch surface.
 */

#include <mosaic/graphics/GraphicsBackendC.h>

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
typedef void (*MosaicPFN_vkVoidFunction)(void);

enum {
    MosaicVKSuccess = 0,
    MosaicVKErrorInitializationFailed = -3,
};

typedef MosaicPFN_vkVoidFunction (*MosaicPFN_vkGetInstanceProcAddr)(MosaicVkInstance,
                                                                    const char*);
typedef MosaicPFN_vkVoidFunction (*MosaicPFN_vkGetDeviceProcAddr)(MosaicVkDevice,
                                                                  const char*);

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

#define MOSAIC_VK_RESOLVE_TYPED(instance, name, type) \
    ((type)MosaicVulkanResolve((instance), (name)))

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
    if (name == NULL || name[0] == '\0') return NULL;
    MosaicPFN_vkGetDeviceProcAddr proc =
        (MosaicPFN_vkGetDeviceProcAddr)MosaicVulkanDirect("vkGetDeviceProcAddr");
    if (proc != NULL) return proc(device, name);
    MosaicPFN_vkVoidFunction resolved = MosaicVulkanResolve(NULL, "vkGetDeviceProcAddr");
    return resolved != NULL
        ? ((MosaicPFN_vkGetDeviceProcAddr)resolved)(device, name)
        : NULL;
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
}

__attribute__((visibility("default")))
MosaicVkResult vkEnumerateInstanceExtensionProperties(const char* layerName,
                                                       uint32_t* count,
                                                       void* properties) {
    typedef MosaicVkResult (*Proc)(const char*, uint32_t*, void*);
    Proc proc = MOSAIC_VK_RESOLVE_TYPED(NULL, "vkEnumerateInstanceExtensionProperties", Proc);
    if (proc == NULL) return MosaicVKErrorInitializationFailed;
    return proc(layerName, count, properties);
}

__attribute__((visibility("default")))
MosaicVkResult vkEnumerateInstanceLayerProperties(uint32_t* count, void* properties) {
    typedef MosaicVkResult (*Proc)(uint32_t*, void*);
    Proc proc = MOSAIC_VK_RESOLVE_TYPED(NULL, "vkEnumerateInstanceLayerProperties", Proc);
    if (proc == NULL) return MosaicVKErrorInitializationFailed;
    return proc(count, properties);
}

__attribute__((visibility("default")))
MosaicVkResult vkEnumerateInstanceVersion(uint32_t* apiVersion) {
    typedef MosaicVkResult (*Proc)(uint32_t*);
    Proc proc = MOSAIC_VK_RESOLVE_TYPED(NULL, "vkEnumerateInstanceVersion", Proc);
    if (proc == NULL) {
        // Vulkan 1.0 loaders are allowed not to expose this symbol. Reporting
        // 1.0 lets callers continue through the normal compatibility path.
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
    return proc(instance, count, devices);
}

__attribute__((visibility("default")))
void vkGetPhysicalDeviceFeatures(MosaicVkPhysicalDevice physicalDevice, void* features) {
    typedef void (*Proc)(MosaicVkPhysicalDevice, void*);
    Proc proc = MOSAIC_VK_RESOLVE_TYPED(NULL, "vkGetPhysicalDeviceFeatures", Proc);
    if (proc != NULL) proc(physicalDevice, features);
}

__attribute__((visibility("default")))
void vkGetPhysicalDeviceProperties(MosaicVkPhysicalDevice physicalDevice, void* properties) {
    typedef void (*Proc)(MosaicVkPhysicalDevice, void*);
    Proc proc = MOSAIC_VK_RESOLVE_TYPED(NULL, "vkGetPhysicalDeviceProperties", Proc);
    if (proc != NULL) proc(physicalDevice, properties);
}

__attribute__((visibility("default")))
void vkGetPhysicalDeviceMemoryProperties(MosaicVkPhysicalDevice physicalDevice,
                                         void* properties) {
    typedef void (*Proc)(MosaicVkPhysicalDevice, void*);
    Proc proc = MOSAIC_VK_RESOLVE_TYPED(NULL, "vkGetPhysicalDeviceMemoryProperties", Proc);
    if (proc != NULL) proc(physicalDevice, properties);
}

__attribute__((visibility("default")))
void vkGetPhysicalDeviceQueueFamilyProperties(MosaicVkPhysicalDevice physicalDevice,
                                              uint32_t* count,
                                              void* properties) {
    typedef void (*Proc)(MosaicVkPhysicalDevice, uint32_t*, void*);
    Proc proc = MOSAIC_VK_RESOLVE_TYPED(NULL, "vkGetPhysicalDeviceQueueFamilyProperties", Proc);
    if (proc != NULL) proc(physicalDevice, count, properties);
}

__attribute__((visibility("default")))
MosaicVkResult vkCreateDevice(MosaicVkPhysicalDevice physicalDevice,
                              const void* createInfo,
                              const void* allocator,
                              MosaicVkDevice* device) {
    typedef MosaicVkResult (*Proc)(MosaicVkPhysicalDevice, const void*, const void*, MosaicVkDevice*);
    Proc proc = MOSAIC_VK_RESOLVE_TYPED(NULL, "vkCreateDevice", Proc);
    if (proc == NULL) {
        if (device != NULL) *device = NULL;
        return MosaicVKErrorInitializationFailed;
    }
    return proc(physicalDevice, createInfo, allocator, device);
}

__attribute__((visibility("default")))
void vkDestroyDevice(MosaicVkDevice device, const void* allocator) {
    typedef void (*Proc)(MosaicVkDevice, const void*);
    Proc proc = (Proc)vkGetDeviceProcAddr(device, "vkDestroyDevice");
    if (proc != NULL) proc(device, allocator);
}

__attribute__((visibility("default")))
void vkGetDeviceQueue(MosaicVkDevice device,
                      uint32_t queueFamilyIndex,
                      uint32_t queueIndex,
                      MosaicVkQueue* queue) {
    typedef void (*Proc)(MosaicVkDevice, uint32_t, uint32_t, MosaicVkQueue*);
    Proc proc = (Proc)vkGetDeviceProcAddr(device, "vkGetDeviceQueue");
    if (proc != NULL) proc(device, queueFamilyIndex, queueIndex, queue);
    else if (queue != NULL) *queue = NULL;
}

__attribute__((visibility("default")))
MosaicVkResult vkDeviceWaitIdle(MosaicVkDevice device) {
    typedef MosaicVkResult (*Proc)(MosaicVkDevice);
    Proc proc = (Proc)vkGetDeviceProcAddr(device, "vkDeviceWaitIdle");
    return proc != NULL ? proc(device) : MosaicVKErrorInitializationFailed;
}

__attribute__((visibility("default")))
MosaicVkResult vkQueueWaitIdle(MosaicVkQueue queue) {
    typedef MosaicVkResult (*Proc)(MosaicVkQueue);
    Proc proc = MOSAIC_VK_RESOLVE_TYPED(NULL, "vkQueueWaitIdle", Proc);
    return proc != NULL ? proc(queue) : MosaicVKErrorInitializationFailed;
}

__attribute__((visibility("default")))
MosaicVkResult vkCreateMetalSurfaceEXT(MosaicVkInstance instance,
                                       const void* createInfo,
                                       const void* allocator,
                                       uint64_t* surface) {
    typedef MosaicVkResult (*Proc)(MosaicVkInstance, const void*, const void*, uint64_t*);
    Proc proc = MOSAIC_VK_RESOLVE_TYPED(instance, "vkCreateMetalSurfaceEXT", Proc);
    if (proc == NULL) {
        if (surface != NULL) *surface = 0;
        return MosaicVKErrorInitializationFailed;
    }
    return proc(instance, createInfo, allocator, surface);
}

#undef MOSAIC_VK_RESOLVE_TYPED
