/*
 * Mosaic — Android Vulkan WSI semantic bridge implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: implements VK_KHR_android_surface and swapchain semantics on top of
 *         Mosaic ANativeWindow, MoltenVK VkImages and the indexed non-global
 *         IOSurface transport. Rendering stays provider-direct; only WSI owns
 *         Android window identity, image acquisition and cross-process present.
 * Changelog:
 * - 2026-09-01: rebuild WSI around tracked instance/device/queue ownership,
 *               blocking acquire timeouts and resize/retirement semantics.
 * - 2026-08-31: initial IOSurface-backed Android Vulkan WSI experiment.
 */
#include <mosaic/android/AndroidVulkanWSI.h>

#include <mosaic/android/AndroidNativeWindowABI.h>
#include <mosaic/graphics/GraphicsBackendC.h>
#include <mosaic/graphics/SharedSurfaceTransport.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace mosaic::android {
namespace {

using VkResult = int32_t;
using VkBool32 = uint32_t;
using VkFlags = uint32_t;
using VkImageUsageFlags = uint32_t;
using VkDeviceSize = uint64_t;
using VkInstance = void*;
using VkPhysicalDevice = void*;
using VkDevice = void*;
using VkQueue = void*;
using VkImage = uint64_t;
using VkDeviceMemory = uint64_t;
using VkSurfaceKHR = uint64_t;
using VkSwapchainKHR = uint64_t;
using VkSemaphore = uint64_t;
using VkFence = uint64_t;
using PFN_vkVoidFunction = void (*)(void);

using PFN_vkGetInstanceProcAddr = PFN_vkVoidFunction (*)(VkInstance, const char*);
using PFN_vkGetDeviceProcAddr = PFN_vkVoidFunction (*)(VkDevice, const char*);

constexpr VkResult kVKSuccess = 0;
constexpr VkResult kVKNotReady = 1;
constexpr VkResult kVKTimeout = 2;
constexpr VkResult kVKIncomplete = 5;
constexpr VkResult kVKErrorOutOfHostMemory = -1;
constexpr VkResult kVKErrorInitializationFailed = -3;
constexpr VkResult kVKErrorExtensionNotPresent = -7;
constexpr VkResult kVKErrorOutOfDateKHR = -1000001004;

constexpr uint32_t kVKStructureTypeInstanceCreateInfo = 1;
constexpr uint32_t kVKStructureTypeSubmitInfo = 4;
constexpr uint32_t kVKStructureTypeMemoryAllocateInfo = 5;
constexpr uint32_t kVKStructureTypeImageCreateInfo = 14;
constexpr uint32_t kVKStructureTypeSwapchainCreateInfoKHR = 1000001000u;
constexpr uint32_t kVKStructureTypePresentInfoKHR = 1000001001u;
constexpr uint32_t kVKStructureTypeAndroidSurfaceCreateInfoKHR = 1000008000u;
constexpr uint32_t kVKStructureTypeAcquireNextImageInfoKHR = 1000060010u;

constexpr uint32_t kVKImageType2D = 1;
constexpr uint32_t kVKFormatB8G8R8A8Unorm = 44;
constexpr uint32_t kVKColorSpaceSRGBNonlinearKHR = 0;
constexpr uint32_t kVKSampleCount1Bit = 0x00000001u;
constexpr uint32_t kVKImageTilingOptimal = 0;
constexpr uint32_t kVKImageLayoutUndefined = 0;
constexpr uint32_t kVKPresentModeFIFOKHR = 2;
constexpr uint32_t kVKSurfaceTransformIdentityBitKHR = 0x00000001u;
constexpr uint32_t kVKCompositeAlphaOpaqueBitKHR = 0x00000001u;
constexpr uint32_t kVKImageUsageTransferSrcBit = 0x00000001u;
constexpr uint32_t kVKImageUsageTransferDstBit = 0x00000002u;
constexpr uint32_t kVKImageUsageColorAttachmentBit = 0x00000010u;
constexpr uint32_t kVKPipelineStageAllCommandsBit = 0x00010000u;
constexpr uint32_t kVKMemoryPropertyDeviceLocalBit = 0x00000001u;

constexpr uint32_t kMinimumSwapchainImages = 2;
constexpr uint32_t kMaximumSwapchainImages = 3;
constexpr uint32_t kMaximumExtent = 8192;
constexpr const char* kAndroidSurfaceExtension = "VK_KHR_android_surface";
constexpr uint32_t kAndroidSurfaceSpecVersion = 6;
constexpr VkImageUsageFlags kSupportedSwapchainUsage =
    kVKImageUsageTransferSrcBit | kVKImageUsageTransferDstBit |
    kVKImageUsageColorAttachmentBit;

struct VkExtent2D { uint32_t width; uint32_t height; };
struct VkExtent3D { uint32_t width; uint32_t height; uint32_t depth; };
struct VkExtensionProperties { char extensionName[256]; uint32_t specVersion; };
struct VkMemoryType { VkFlags propertyFlags; uint32_t heapIndex; };
struct VkMemoryHeap { VkDeviceSize size; VkFlags flags; };
struct VkPhysicalDeviceMemoryProperties {
    uint32_t memoryTypeCount;
    VkMemoryType memoryTypes[32];
    uint32_t memoryHeapCount;
    VkMemoryHeap memoryHeaps[16];
};

struct VkInstanceCreateInfo {
    uint32_t sType;
    const void* pNext;
    VkFlags flags;
    const void* pApplicationInfo;
    uint32_t enabledLayerCount;
    const char* const* ppEnabledLayerNames;
    uint32_t enabledExtensionCount;
    const char* const* ppEnabledExtensionNames;
};

struct VkAndroidSurfaceCreateInfoKHR {
    uint32_t sType;
    const void* pNext;
    VkFlags flags;
    void* window;
};

struct VkSurfaceCapabilitiesKHR {
    uint32_t minImageCount;
    uint32_t maxImageCount;
    VkExtent2D currentExtent;
    VkExtent2D minImageExtent;
    VkExtent2D maxImageExtent;
    uint32_t maxImageArrayLayers;
    VkFlags supportedTransforms;
    VkFlags currentTransform;
    VkFlags supportedCompositeAlpha;
    VkImageUsageFlags supportedUsageFlags;
};

struct VkSurfaceFormatKHR { uint32_t format; uint32_t colorSpace; };
struct VkPhysicalDeviceSurfaceInfo2KHR {
    uint32_t sType;
    const void* pNext;
    VkSurfaceKHR surface;
};
struct VkSurfaceCapabilities2KHR {
    uint32_t sType;
    void* pNext;
    VkSurfaceCapabilitiesKHR surfaceCapabilities;
};
struct VkSurfaceFormat2KHR {
    uint32_t sType;
    void* pNext;
    VkSurfaceFormatKHR surfaceFormat;
};

struct VkSwapchainCreateInfoKHR {
    uint32_t sType;
    const void* pNext;
    VkFlags flags;
    VkSurfaceKHR surface;
    uint32_t minImageCount;
    uint32_t imageFormat;
    uint32_t imageColorSpace;
    VkExtent2D imageExtent;
    uint32_t imageArrayLayers;
    VkImageUsageFlags imageUsage;
    uint32_t imageSharingMode;
    uint32_t queueFamilyIndexCount;
    const uint32_t* pQueueFamilyIndices;
    VkFlags preTransform;
    VkFlags compositeAlpha;
    uint32_t presentMode;
    VkBool32 clipped;
    VkSwapchainKHR oldSwapchain;
};

struct VkPresentInfoKHR {
    uint32_t sType;
    const void* pNext;
    uint32_t waitSemaphoreCount;
    const VkSemaphore* pWaitSemaphores;
    uint32_t swapchainCount;
    const VkSwapchainKHR* pSwapchains;
    const uint32_t* pImageIndices;
    VkResult* pResults;
};

struct VkAcquireNextImageInfoKHR {
    uint32_t sType;
    const void* pNext;
    VkSwapchainKHR swapchain;
    uint64_t timeout;
    VkSemaphore semaphore;
    VkFence fence;
    uint32_t deviceMask;
};

struct VkImageCreateInfo {
    uint32_t sType;
    const void* pNext;
    VkFlags flags;
    uint32_t imageType;
    uint32_t format;
    VkExtent3D extent;
    uint32_t mipLevels;
    uint32_t arrayLayers;
    uint32_t samples;
    uint32_t tiling;
    VkImageUsageFlags usage;
    uint32_t sharingMode;
    uint32_t queueFamilyIndexCount;
    const uint32_t* pQueueFamilyIndices;
    uint32_t initialLayout;
};

struct VkMemoryRequirements {
    VkDeviceSize size;
    VkDeviceSize alignment;
    uint32_t memoryTypeBits;
};
struct VkMemoryAllocateInfo {
    uint32_t sType;
    const void* pNext;
    VkDeviceSize allocationSize;
    uint32_t memoryTypeIndex;
};
struct VkSubmitInfo {
    uint32_t sType;
    const void* pNext;
    uint32_t waitSemaphoreCount;
    const VkSemaphore* pWaitSemaphores;
    const uint32_t* pWaitDstStageMask;
    uint32_t commandBufferCount;
    const void* pCommandBuffers;
    uint32_t signalSemaphoreCount;
    const VkSemaphore* pSignalSemaphores;
};

struct SharedSurfaceDeleter {
    void operator()(MOSAICSharedIOSurface* surface) const noexcept {
        MOSAICSharedIOSurfaceDestroy(surface);
    }
};
using SharedSurfacePtr = std::unique_ptr<MOSAICSharedIOSurface, SharedSurfaceDeleter>;

struct SemanticSurface {
    VkInstance instance = nullptr;
    std::shared_ptr<AndroidNativeWindow> window;
};
struct SwapchainImage {
    VkImage image = 0;
    VkDeviceMemory memory = 0;
    SharedSurfacePtr surface;
    bool acquired = false;
};
struct SemanticSwapchain {
    VkDevice device = nullptr;
    std::shared_ptr<SemanticSurface> surface;
    const void* allocator = nullptr;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t format = kVKFormatB8G8R8A8Unorm;
    uint32_t nextAcquire = 0;
    uint32_t generation = 0;
    bool retired = false;
    std::vector<SwapchainImage> images;
};

std::mutex& stateMutex() {
    static auto* mutex = new std::mutex;
    return *mutex;
}
std::condition_variable& stateCondition() {
    static auto* condition = new std::condition_variable;
    return *condition;
}
std::unordered_map<SemanticSurface*, std::shared_ptr<SemanticSurface>>& surfaceMap() {
    static auto* map = new std::unordered_map<SemanticSurface*, std::shared_ptr<SemanticSurface>>;
    return *map;
}
std::unordered_map<SemanticSwapchain*, std::shared_ptr<SemanticSwapchain>>& swapchainMap() {
    static auto* map = new std::unordered_map<SemanticSwapchain*, std::shared_ptr<SemanticSwapchain>>;
    return *map;
}
std::unordered_map<VkPhysicalDevice, VkInstance>& instanceByPhysical() {
    static auto* map = new std::unordered_map<VkPhysicalDevice, VkInstance>;
    return *map;
}
std::unordered_map<VkDevice, VkPhysicalDevice>& physicalByDevice() {
    static auto* map = new std::unordered_map<VkDevice, VkPhysicalDevice>;
    return *map;
}
std::unordered_map<VkDevice, VkQueue>& firstQueueByDevice() {
    static auto* map = new std::unordered_map<VkDevice, VkQueue>;
    return *map;
}
std::unordered_map<VkQueue, VkDevice>& deviceByQueue() {
    static auto* map = new std::unordered_map<VkQueue, VkDevice>;
    return *map;
}

template <typename Function>
Function directProviderFunction(const char* name) noexcept {
    return reinterpret_cast<Function>(
        MOSAICGraphicsResolveBackendSymbol(MOSAICGraphicsBackendMoltenVK, name));
}

PFN_vkGetInstanceProcAddr providerGIPA() noexcept {
    return directProviderFunction<PFN_vkGetInstanceProcAddr>("vkGetInstanceProcAddr");
}
PFN_vkGetDeviceProcAddr providerGDPA() noexcept {
    return directProviderFunction<PFN_vkGetDeviceProcAddr>("vkGetDeviceProcAddr");
}

VkInstance instanceForPhysical(VkPhysicalDevice physicalDevice) {
    std::lock_guard lock(stateMutex());
    const auto it = instanceByPhysical().find(physicalDevice);
    return it == instanceByPhysical().end() ? nullptr : it->second;
}
VkPhysicalDevice physicalForDevice(VkDevice device) {
    std::lock_guard lock(stateMutex());
    const auto it = physicalByDevice().find(device);
    return it == physicalByDevice().end() ? nullptr : it->second;
}
VkInstance instanceForDevice(VkDevice device) {
    std::lock_guard lock(stateMutex());
    const auto physicalIt = physicalByDevice().find(device);
    if (physicalIt == physicalByDevice().end()) return nullptr;
    const auto instanceIt = instanceByPhysical().find(physicalIt->second);
    return instanceIt == instanceByPhysical().end() ? nullptr : instanceIt->second;
}
VkDevice deviceForQueue(VkQueue queue) {
    std::lock_guard lock(stateMutex());
    const auto it = deviceByQueue().find(queue);
    return it == deviceByQueue().end() ? nullptr : it->second;
}
VkQueue firstQueue(VkDevice device) {
    std::lock_guard lock(stateMutex());
    const auto it = firstQueueByDevice().find(device);
    return it == firstQueueByDevice().end() ? nullptr : it->second;
}

template <typename Function>
Function providerGlobalFunction(const char* name) noexcept {
    if (auto direct = directProviderFunction<Function>(name)) return direct;
    auto gipa = providerGIPA();
    return gipa != nullptr ? reinterpret_cast<Function>(gipa(nullptr, name)) : nullptr;
}

template <typename Function>
Function providerInstanceFunction(VkInstance instance, const char* name) noexcept {
    if (auto direct = directProviderFunction<Function>(name)) return direct;
    auto gipa = providerGIPA();
    return gipa != nullptr ? reinterpret_cast<Function>(gipa(instance, name)) : nullptr;
}

template <typename Function>
Function providerDeviceFunction(VkDevice device, const char* name) noexcept {
    if (auto direct = directProviderFunction<Function>(name)) return direct;
    auto gdpa = providerGDPA();
    if (gdpa != nullptr && device != nullptr) {
        if (auto resolved = gdpa(device, name)) return reinterpret_cast<Function>(resolved);
    }
    auto gipa = providerGIPA();
    const VkInstance instance = instanceForDevice(device);
    return gipa != nullptr ? reinterpret_cast<Function>(gipa(instance, name)) : nullptr;
}

template <typename Function>
void* functionAddress(Function function) noexcept {
    static_assert(sizeof(Function) == sizeof(void*));
    void* address = nullptr;
    std::memcpy(&address, &function, sizeof(address));
    return address;
}

VkSurfaceKHR surfaceHandle(SemanticSurface* surface) noexcept {
    return static_cast<VkSurfaceKHR>(reinterpret_cast<uintptr_t>(surface));
}
VkSwapchainKHR swapchainHandle(SemanticSwapchain* swapchain) noexcept {
    return static_cast<VkSwapchainKHR>(reinterpret_cast<uintptr_t>(swapchain));
}
std::shared_ptr<SemanticSurface> retainSurface(VkSurfaceKHR handle) {
    auto* key = reinterpret_cast<SemanticSurface*>(static_cast<uintptr_t>(handle));
    std::lock_guard lock(stateMutex());
    const auto it = surfaceMap().find(key);
    return it == surfaceMap().end() ? std::shared_ptr<SemanticSurface>{} : it->second;
}
std::shared_ptr<SemanticSwapchain> retainSwapchain(VkSwapchainKHR handle) {
    auto* key = reinterpret_cast<SemanticSwapchain*>(static_cast<uintptr_t>(handle));
    std::lock_guard lock(stateMutex());
    const auto it = swapchainMap().find(key);
    return it == swapchainMap().end() ? std::shared_ptr<SemanticSwapchain>{} : it->second;
}

bool validExtent(uint32_t width, uint32_t height) noexcept {
    return width > 0 && height > 0 && width <= kMaximumExtent && height <= kMaximumExtent;
}
bool swapchainExtentCurrent(const SemanticSwapchain& swapchain) noexcept {
    return swapchain.surface && swapchain.surface->window &&
           swapchain.surface->window->width() == swapchain.width &&
           swapchain.surface->window->height() == swapchain.height;
}

uint32_t selectMemoryType(VkDevice device, uint32_t compatibleBits) {
    const VkPhysicalDevice physicalDevice = physicalForDevice(device);
    if (physicalDevice == nullptr || compatibleBits == 0) return UINT32_MAX;
    using Proc = void (*)(VkPhysicalDevice, VkPhysicalDeviceMemoryProperties*);
    auto proc = providerInstanceFunction<Proc>(instanceForPhysical(physicalDevice),
                                               "vkGetPhysicalDeviceMemoryProperties");
    if (proc == nullptr) return UINT32_MAX;
    VkPhysicalDeviceMemoryProperties properties{};
    proc(physicalDevice, &properties);
    const uint32_t count = std::min(properties.memoryTypeCount, 32u);
    uint32_t fallback = UINT32_MAX;
    for (uint32_t index = 0; index < count; ++index) {
        if ((compatibleBits & (1u << index)) == 0) continue;
        if (fallback == UINT32_MAX) fallback = index;
        if ((properties.memoryTypes[index].propertyFlags & kVKMemoryPropertyDeviceLocalBit) != 0) {
            return index;
        }
    }
    return fallback;
}

void destroySwapchainImages(SemanticSwapchain& swapchain) {
    using DestroyImage = void (*)(VkDevice, VkImage, const void*);
    using FreeMemory = void (*)(VkDevice, VkDeviceMemory, const void*);
    auto destroyImage = providerDeviceFunction<DestroyImage>(swapchain.device, "vkDestroyImage");
    auto freeMemory = providerDeviceFunction<FreeMemory>(swapchain.device, "vkFreeMemory");
    for (auto& slot : swapchain.images) {
        if (slot.image != 0 && destroyImage != nullptr) {
            destroyImage(swapchain.device, slot.image, swapchain.allocator);
            slot.image = 0;
        }
        if (slot.memory != 0 && freeMemory != nullptr) {
            freeMemory(swapchain.device, slot.memory, swapchain.allocator);
            slot.memory = 0;
        }
        slot.surface.reset();
        slot.acquired = false;
    }
    swapchain.images.clear();
}

VkResult createSwapchainImage(SemanticSwapchain& swapchain,
                              const VkSwapchainCreateInfoKHR& createInfo,
                              uint32_t surfaceIndex,
                              SwapchainImage& out) {
    using CreateImage = VkResult (*)(VkDevice, const VkImageCreateInfo*, const void*, VkImage*);
    using UseIOSurface = VkResult (*)(VkImage, void*);
    using GetMemoryRequirements = void (*)(VkDevice, VkImage, VkMemoryRequirements*);
    using AllocateMemory = VkResult (*)(VkDevice, const VkMemoryAllocateInfo*, const void*, VkDeviceMemory*);
    using BindImageMemory = VkResult (*)(VkDevice, VkImage, VkDeviceMemory, VkDeviceSize);
    using DestroyImage = void (*)(VkDevice, VkImage, const void*);
    using FreeMemory = void (*)(VkDevice, VkDeviceMemory, const void*);

    auto createImage = providerDeviceFunction<CreateImage>(swapchain.device, "vkCreateImage");
    auto useIOSurface = directProviderFunction<UseIOSurface>("vkUseIOSurfaceMVK");
    auto getRequirements = providerDeviceFunction<GetMemoryRequirements>(
        swapchain.device, "vkGetImageMemoryRequirements");
    auto allocateMemory = providerDeviceFunction<AllocateMemory>(swapchain.device, "vkAllocateMemory");
    auto bindMemory = providerDeviceFunction<BindImageMemory>(swapchain.device, "vkBindImageMemory");
    auto destroyImage = providerDeviceFunction<DestroyImage>(swapchain.device, "vkDestroyImage");
    auto freeMemory = providerDeviceFunction<FreeMemory>(swapchain.device, "vkFreeMemory");
    if (createImage == nullptr || useIOSurface == nullptr || getRequirements == nullptr ||
        allocateMemory == nullptr || bindMemory == nullptr) {
        return kVKErrorExtensionNotPresent;
    }

    SharedSurfacePtr shared(MOSAICSharedIOSurfaceCreate(
        createInfo.imageExtent.width, createInfo.imageExtent.height));
    if (!shared) return kVKErrorOutOfHostMemory;

    VkImageCreateInfo imageInfo{};
    imageInfo.sType = kVKStructureTypeImageCreateInfo;
    imageInfo.imageType = kVKImageType2D;
    imageInfo.format = createInfo.imageFormat;
    imageInfo.extent = {createInfo.imageExtent.width, createInfo.imageExtent.height, 1};
    imageInfo.mipLevels = 1;
    imageInfo.arrayLayers = 1;
    imageInfo.samples = kVKSampleCount1Bit;
    imageInfo.tiling = kVKImageTilingOptimal;
    imageInfo.usage = createInfo.imageUsage;
    imageInfo.sharingMode = createInfo.imageSharingMode;
    imageInfo.queueFamilyIndexCount = createInfo.queueFamilyIndexCount;
    imageInfo.pQueueFamilyIndices = createInfo.pQueueFamilyIndices;
    imageInfo.initialLayout = kVKImageLayoutUndefined;

    VkImage image = 0;
    VkResult result = createImage(swapchain.device, &imageInfo, swapchain.allocator, &image);
    if (result != kVKSuccess) return result;

    void* ioSurfaceObject = MOSAICSharedIOSurfaceGetObject(shared.get());
    result = ioSurfaceObject != nullptr ? useIOSurface(image, ioSurfaceObject)
                                        : kVKErrorInitializationFailed;
    if (result != kVKSuccess) {
        if (destroyImage != nullptr) destroyImage(swapchain.device, image, swapchain.allocator);
        return result;
    }

    VkMemoryRequirements requirements{};
    getRequirements(swapchain.device, image, &requirements);
    const uint32_t memoryTypeIndex = selectMemoryType(swapchain.device,
                                                      requirements.memoryTypeBits);
    if (requirements.size == 0 || memoryTypeIndex == UINT32_MAX) {
        if (destroyImage != nullptr) destroyImage(swapchain.device, image, swapchain.allocator);
        return kVKErrorInitializationFailed;
    }

    VkMemoryAllocateInfo allocation{};
    allocation.sType = kVKStructureTypeMemoryAllocateInfo;
    allocation.allocationSize = requirements.size;
    allocation.memoryTypeIndex = memoryTypeIndex;
    VkDeviceMemory memory = 0;
    result = allocateMemory(swapchain.device, &allocation, swapchain.allocator, &memory);
    if (result != kVKSuccess) {
        if (destroyImage != nullptr) destroyImage(swapchain.device, image, swapchain.allocator);
        return result;
    }

    result = bindMemory(swapchain.device, image, memory, 0);
    if (result != kVKSuccess) {
        if (freeMemory != nullptr) freeMemory(swapchain.device, memory, swapchain.allocator);
        if (destroyImage != nullptr) destroyImage(swapchain.device, image, swapchain.allocator);
        return result;
    }

    if (!MOSAICSharedSurfaceTransportBindIndexed(
            swapchain.surface->window->windowID(), surfaceIndex, shared.get())) {
        if (destroyImage != nullptr) destroyImage(swapchain.device, image, swapchain.allocator);
        if (freeMemory != nullptr) freeMemory(swapchain.device, memory, swapchain.allocator);
        return kVKErrorInitializationFailed;
    }

    out.image = image;
    out.memory = memory;
    out.surface = std::move(shared);
    return kVKSuccess;
}

VkResult submitAcquireSignal(VkDevice device, VkSemaphore semaphore, VkFence fence) {
    if (semaphore == 0 && fence == 0) return kVKSuccess;
    const VkQueue queue = firstQueue(device);
    if (queue == nullptr) return kVKNotReady;
    using QueueSubmit = VkResult (*)(VkQueue, uint32_t, const VkSubmitInfo*, VkFence);
    auto queueSubmit = providerDeviceFunction<QueueSubmit>(device, "vkQueueSubmit");
    if (queueSubmit == nullptr) return kVKErrorInitializationFailed;
    VkSubmitInfo submit{};
    submit.sType = kVKStructureTypeSubmitInfo;
    submit.signalSemaphoreCount = semaphore != 0 ? 1u : 0u;
    submit.pSignalSemaphores = semaphore != 0 ? &semaphore : nullptr;
    return queueSubmit(queue, 1, &submit, fence);
}

VkResult waitPresentDependencies(VkQueue queue,
                                 VkDevice device,
                                 uint32_t waitCount,
                                 const VkSemaphore* waits) {
    if (waitCount != 0 && waits == nullptr) return kVKErrorInitializationFailed;
    using QueueSubmit = VkResult (*)(VkQueue, uint32_t, const VkSubmitInfo*, VkFence);
    using QueueWaitIdle = VkResult (*)(VkQueue);
    auto queueSubmit = providerDeviceFunction<QueueSubmit>(device, "vkQueueSubmit");
    auto waitIdle = providerDeviceFunction<QueueWaitIdle>(device, "vkQueueWaitIdle");
    if (waitIdle == nullptr || (waitCount != 0 && queueSubmit == nullptr)) {
        return kVKErrorInitializationFailed;
    }
    if (waitCount != 0) {
        std::vector<uint32_t> stages(waitCount, kVKPipelineStageAllCommandsBit);
        VkSubmitInfo submit{};
        submit.sType = kVKStructureTypeSubmitInfo;
        submit.waitSemaphoreCount = waitCount;
        submit.pWaitSemaphores = waits;
        submit.pWaitDstStageMask = stages.data();
        const VkResult result = queueSubmit(queue, 1, &submit, 0);
        if (result != kVKSuccess) return result;
    }
    return waitIdle(queue);
}

bool hasAvailableImageLocked(const SemanticSwapchain& swapchain) {
    return std::any_of(swapchain.images.begin(), swapchain.images.end(),
                       [](const SwapchainImage& image) { return !image.acquired; });
}
uint32_t acquireAvailableImageLocked(SemanticSwapchain& swapchain) {
    const uint32_t count = static_cast<uint32_t>(swapchain.images.size());
    for (uint32_t offset = 0; offset < count; ++offset) {
        const uint32_t candidate = (swapchain.nextAcquire + offset) % count;
        if (swapchain.images[candidate].acquired) continue;
        swapchain.images[candidate].acquired = true;
        swapchain.nextAcquire = (candidate + 1u) % count;
        return candidate;
    }
    return UINT32_MAX;
}

VkResult mosaicVkEnumerateInstanceExtensionProperties(const char* layerName,
                                                       uint32_t* count,
                                                       VkExtensionProperties* properties) {
    using Proc = VkResult (*)(const char*, uint32_t*, VkExtensionProperties*);
    auto proc = providerGlobalFunction<Proc>("vkEnumerateInstanceExtensionProperties");
    if (count == nullptr || proc == nullptr) return kVKErrorInitializationFailed;
    if (layerName != nullptr) return proc(layerName, count, properties);

    uint32_t providerCount = 0;
    VkResult result = proc(nullptr, &providerCount, nullptr);
    if (result != kVKSuccess) return result;
    std::vector<VkExtensionProperties> provider(providerCount);
    if (providerCount != 0) {
        uint32_t fetched = providerCount;
        result = proc(nullptr, &fetched, provider.data());
        if (result != kVKSuccess && result != kVKIncomplete) return result;
        providerCount = std::min(providerCount, fetched);
        provider.resize(providerCount);
    }
    const bool providerHasAndroid = std::any_of(
        provider.begin(), provider.end(), [](const VkExtensionProperties& property) {
            return std::strncmp(property.extensionName, kAndroidSurfaceExtension,
                                sizeof(property.extensionName)) == 0;
        });
    const uint32_t total = providerCount + (providerHasAndroid ? 0u : 1u);
    if (properties == nullptr) {
        *count = total;
        return kVKSuccess;
    }

    const uint32_t capacity = *count;
    uint32_t written = 0;
    for (; written < capacity && written < providerCount; ++written) {
        properties[written] = provider[written];
    }
    if (!providerHasAndroid && written < capacity) {
        VkExtensionProperties android{};
        std::strncpy(android.extensionName, kAndroidSurfaceExtension,
                     sizeof(android.extensionName) - 1u);
        android.specVersion = kAndroidSurfaceSpecVersion;
        properties[written++] = android;
    }
    *count = written;
    return written < total ? kVKIncomplete : kVKSuccess;
}

VkResult mosaicVkCreateInstance(const VkInstanceCreateInfo* createInfo,
                                const void* allocator,
                                VkInstance* instance) {
    using Proc = VkResult (*)(const VkInstanceCreateInfo*, const void*, VkInstance*);
    auto proc = providerGlobalFunction<Proc>("vkCreateInstance");
    if (instance == nullptr) return kVKErrorInitializationFailed;
    *instance = nullptr;
    if (proc == nullptr || createInfo == nullptr ||
        createInfo->sType != kVKStructureTypeInstanceCreateInfo ||
        (createInfo->enabledExtensionCount != 0 &&
         createInfo->ppEnabledExtensionNames == nullptr)) {
        return kVKErrorInitializationFailed;
    }

    std::vector<const char*> extensions;
    extensions.reserve(createInfo->enabledExtensionCount);
    for (uint32_t index = 0; index < createInfo->enabledExtensionCount; ++index) {
        const char* extension = createInfo->ppEnabledExtensionNames[index];
        if (extension != nullptr && std::strcmp(extension, kAndroidSurfaceExtension) == 0) continue;
        extensions.push_back(extension);
    }
    VkInstanceCreateInfo providerInfo = *createInfo;
    providerInfo.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
    providerInfo.ppEnabledExtensionNames = extensions.empty() ? nullptr : extensions.data();
    return proc(&providerInfo, allocator, instance);
}

VkResult mosaicVkEnumeratePhysicalDevices(VkInstance instance,
                                          uint32_t* count,
                                          VkPhysicalDevice* devices) {
    using Proc = VkResult (*)(VkInstance, uint32_t*, VkPhysicalDevice*);
    auto proc = providerInstanceFunction<Proc>(instance, "vkEnumeratePhysicalDevices");
    if (instance == nullptr || count == nullptr || proc == nullptr) {
        return kVKErrorInitializationFailed;
    }
    const VkResult result = proc(instance, count, devices);
    if ((result == kVKSuccess || result == kVKIncomplete) && devices != nullptr) {
        std::lock_guard lock(stateMutex());
        for (uint32_t index = 0; index < *count; ++index) {
            if (devices[index] != nullptr) instanceByPhysical()[devices[index]] = instance;
        }
    }
    return result;
}

VkResult mosaicVkCreateDevice(VkPhysicalDevice physicalDevice,
                              const void* createInfo,
                              const void* allocator,
                              VkDevice* device) {
    using Proc = VkResult (*)(VkPhysicalDevice, const void*, const void*, VkDevice*);
    if (device == nullptr) return kVKErrorInitializationFailed;
    *device = nullptr;
    const VkInstance instance = instanceForPhysical(physicalDevice);
    auto proc = providerInstanceFunction<Proc>(instance, "vkCreateDevice");
    if (physicalDevice == nullptr || instance == nullptr || proc == nullptr) {
        return kVKErrorInitializationFailed;
    }
    const VkResult result = proc(physicalDevice, createInfo, allocator, device);
    if (result == kVKSuccess && *device != nullptr) {
        std::lock_guard lock(stateMutex());
        physicalByDevice()[*device] = physicalDevice;
    }
    return result;
}

void mosaicVkDestroyInstance(VkInstance instance, const void* allocator) {
    using Proc = void (*)(VkInstance, const void*);
    if (instance == nullptr) return;
    {
        std::lock_guard lock(stateMutex());
        for (auto it = surfaceMap().begin(); it != surfaceMap().end();) {
            if (it->second->instance == instance) it = surfaceMap().erase(it);
            else ++it;
        }
        for (auto it = instanceByPhysical().begin(); it != instanceByPhysical().end();) {
            if (it->second == instance) it = instanceByPhysical().erase(it);
            else ++it;
        }
    }
    auto proc = providerInstanceFunction<Proc>(instance, "vkDestroyInstance");
    if (proc != nullptr) proc(instance, allocator);
}

VkResult mosaicVkCreateAndroidSurfaceKHR(VkInstance instance,
                                         const VkAndroidSurfaceCreateInfoKHR* createInfo,
                                         const void*,
                                         VkSurfaceKHR* surface) {
    if (surface == nullptr) return kVKErrorInitializationFailed;
    *surface = 0;
    if (instance == nullptr || createInfo == nullptr ||
        createInfo->sType != kVKStructureTypeAndroidSurfaceCreateInfoKHR ||
        createInfo->window == nullptr) {
        return kVKErrorInitializationFailed;
    }
    auto nativeWindow = androidNativeWindowRetainResolved(
        static_cast<AndroidNativeWindowRef*>(createInfo->window));
    if (!nativeWindow || !validExtent(nativeWindow->width(), nativeWindow->height())) {
        return kVKErrorInitializationFailed;
    }
    auto semantic = std::make_shared<SemanticSurface>();
    semantic->instance = instance;
    semantic->window = std::move(nativeWindow);
    SemanticSurface* key = semantic.get();
    {
        std::lock_guard lock(stateMutex());
        surfaceMap().emplace(key, semantic);
    }
    *surface = surfaceHandle(key);
    return kVKSuccess;
}

void mosaicVkDestroySurfaceKHR(VkInstance instance, VkSurfaceKHR surface, const void*) {
    auto* key = reinterpret_cast<SemanticSurface*>(static_cast<uintptr_t>(surface));
    std::lock_guard lock(stateMutex());
    const auto it = surfaceMap().find(key);
    if (it != surfaceMap().end() && it->second->instance == instance) surfaceMap().erase(it);
}

bool surfaceBelongsToPhysical(VkPhysicalDevice physicalDevice,
                              const std::shared_ptr<SemanticSurface>& surface) {
    return physicalDevice != nullptr && surface &&
           instanceForPhysical(physicalDevice) == surface->instance;
}

VkResult mosaicVkGetPhysicalDeviceSurfaceSupportKHR(VkPhysicalDevice physicalDevice,
                                                     uint32_t,
                                                     VkSurfaceKHR surface,
                                                     VkBool32* supported) {
    if (supported == nullptr) return kVKErrorInitializationFailed;
    auto semantic = retainSurface(surface);
    *supported = surfaceBelongsToPhysical(physicalDevice, semantic) ? 1u : 0u;
    return *supported != 0 ? kVKSuccess : kVKErrorInitializationFailed;
}

VkResult fillSurfaceCapabilities(VkPhysicalDevice physicalDevice,
                                 VkSurfaceKHR surface,
                                 VkSurfaceCapabilitiesKHR* capabilities) {
    auto semantic = retainSurface(surface);
    if (!surfaceBelongsToPhysical(physicalDevice, semantic) || capabilities == nullptr) {
        return kVKErrorInitializationFailed;
    }
    const uint32_t width = semantic->window->width();
    const uint32_t height = semantic->window->height();
    if (!validExtent(width, height)) return kVKErrorOutOfDateKHR;
    capabilities->minImageCount = kMinimumSwapchainImages;
    capabilities->maxImageCount = kMaximumSwapchainImages;
    capabilities->currentExtent = {width, height};
    capabilities->minImageExtent = {1, 1};
    capabilities->maxImageExtent = {kMaximumExtent, kMaximumExtent};
    capabilities->maxImageArrayLayers = 1;
    capabilities->supportedTransforms = kVKSurfaceTransformIdentityBitKHR;
    capabilities->currentTransform = kVKSurfaceTransformIdentityBitKHR;
    capabilities->supportedCompositeAlpha = kVKCompositeAlphaOpaqueBitKHR;
    capabilities->supportedUsageFlags = kSupportedSwapchainUsage;
    return kVKSuccess;
}

VkResult mosaicVkGetPhysicalDeviceSurfaceCapabilitiesKHR(
    VkPhysicalDevice physicalDevice, VkSurfaceKHR surface,
    VkSurfaceCapabilitiesKHR* capabilities) {
    return fillSurfaceCapabilities(physicalDevice, surface, capabilities);
}
VkResult mosaicVkGetPhysicalDeviceSurfaceCapabilities2KHR(
    VkPhysicalDevice physicalDevice, const VkPhysicalDeviceSurfaceInfo2KHR* info,
    VkSurfaceCapabilities2KHR* capabilities) {
    if (info == nullptr || capabilities == nullptr) return kVKErrorInitializationFailed;
    return fillSurfaceCapabilities(physicalDevice, info->surface,
                                   &capabilities->surfaceCapabilities);
}

VkResult mosaicVkGetPhysicalDeviceSurfaceFormatsKHR(VkPhysicalDevice physicalDevice,
                                                     VkSurfaceKHR surface,
                                                     uint32_t* count,
                                                     VkSurfaceFormatKHR* formats) {
    auto semantic = retainSurface(surface);
    if (!surfaceBelongsToPhysical(physicalDevice, semantic) || count == nullptr) {
        return kVKErrorInitializationFailed;
    }
    if (formats == nullptr) { *count = 1; return kVKSuccess; }
    const uint32_t capacity = *count;
    if (capacity == 0) { *count = 0; return kVKIncomplete; }
    formats[0] = {kVKFormatB8G8R8A8Unorm, kVKColorSpaceSRGBNonlinearKHR};
    *count = 1;
    return kVKSuccess;
}
VkResult mosaicVkGetPhysicalDeviceSurfaceFormats2KHR(
    VkPhysicalDevice physicalDevice, const VkPhysicalDeviceSurfaceInfo2KHR* info,
    uint32_t* count, VkSurfaceFormat2KHR* formats) {
    if (info == nullptr || count == nullptr) return kVKErrorInitializationFailed;
    auto semantic = retainSurface(info->surface);
    if (!surfaceBelongsToPhysical(physicalDevice, semantic)) return kVKErrorInitializationFailed;
    if (formats == nullptr) { *count = 1; return kVKSuccess; }
    const uint32_t capacity = *count;
    if (capacity == 0) { *count = 0; return kVKIncomplete; }
    formats[0].surfaceFormat = {kVKFormatB8G8R8A8Unorm, kVKColorSpaceSRGBNonlinearKHR};
    *count = 1;
    return kVKSuccess;
}
VkResult mosaicVkGetPhysicalDeviceSurfacePresentModesKHR(
    VkPhysicalDevice physicalDevice, VkSurfaceKHR surface,
    uint32_t* count, uint32_t* modes) {
    auto semantic = retainSurface(surface);
    if (!surfaceBelongsToPhysical(physicalDevice, semantic) || count == nullptr) {
        return kVKErrorInitializationFailed;
    }
    if (modes == nullptr) { *count = 1; return kVKSuccess; }
    const uint32_t capacity = *count;
    if (capacity == 0) { *count = 0; return kVKIncomplete; }
    modes[0] = kVKPresentModeFIFOKHR;
    *count = 1;
    return kVKSuccess;
}

VkResult mosaicVkCreateSwapchainKHR(VkDevice device,
                                    const VkSwapchainCreateInfoKHR* createInfo,
                                    const void* allocator,
                                    VkSwapchainKHR* swapchain) {
    if (swapchain == nullptr) return kVKErrorInitializationFailed;
    *swapchain = 0;
    if (device == nullptr || createInfo == nullptr ||
        createInfo->sType != kVKStructureTypeSwapchainCreateInfoKHR ||
        !MOSAICSharedSurfaceTransportAvailable()) {
        return kVKErrorInitializationFailed;
    }
    const VkPhysicalDevice physicalDevice = physicalForDevice(device);
    auto surface = retainSurface(createInfo->surface);
    if (physicalDevice == nullptr || !surfaceBelongsToPhysical(physicalDevice, surface)) {
        return kVKErrorInitializationFailed;
    }
    if (createInfo->imageFormat != kVKFormatB8G8R8A8Unorm ||
        createInfo->imageColorSpace != kVKColorSpaceSRGBNonlinearKHR ||
        createInfo->imageArrayLayers != 1 ||
        createInfo->presentMode != kVKPresentModeFIFOKHR ||
        createInfo->preTransform != kVKSurfaceTransformIdentityBitKHR ||
        createInfo->compositeAlpha != kVKCompositeAlphaOpaqueBitKHR ||
        createInfo->minImageCount < kMinimumSwapchainImages ||
        createInfo->minImageCount > kMaximumSwapchainImages ||
        createInfo->imageUsage == 0 ||
        (createInfo->imageUsage & ~kSupportedSwapchainUsage) != 0) {
        return kVKErrorInitializationFailed;
    }
    const uint32_t width = surface->window->width();
    const uint32_t height = surface->window->height();
    if (!validExtent(width, height) || createInfo->imageExtent.width != width ||
        createInfo->imageExtent.height != height) {
        return kVKErrorOutOfDateKHR;
    }

    std::shared_ptr<SemanticSwapchain> old;
    if (createInfo->oldSwapchain != 0) {
        old = retainSwapchain(createInfo->oldSwapchain);
        if (!old || old->device != device || old->surface.get() != surface.get()) {
            return kVKErrorInitializationFailed;
        }
    }

    auto semantic = std::make_shared<SemanticSwapchain>();
    semantic->device = device;
    semantic->surface = std::move(surface);
    semantic->allocator = allocator;
    semantic->width = width;
    semantic->height = height;
    semantic->format = createInfo->imageFormat;
    semantic->images.resize(createInfo->minImageCount);
    for (uint32_t index = 0; index < semantic->images.size(); ++index) {
        const VkResult result = createSwapchainImage(*semantic, *createInfo, index,
                                                     semantic->images[index]);
        if (result != kVKSuccess) {
            destroySwapchainImages(*semantic);
            return result;
        }
    }

    SemanticSwapchain* key = semantic.get();
    {
        std::lock_guard lock(stateMutex());
        swapchainMap().emplace(key, semantic);
        if (old) old->retired = true;
    }
    stateCondition().notify_all();
    *swapchain = swapchainHandle(key);
    return kVKSuccess;
}

void mosaicVkDestroySwapchainKHR(VkDevice device, VkSwapchainKHR swapchain, const void*) {
    auto semantic = retainSwapchain(swapchain);
    if (!semantic || semantic->device != device) return;
    {
        std::lock_guard lock(stateMutex());
        semantic->retired = true;
        swapchainMap().erase(semantic.get());
    }
    stateCondition().notify_all();
    destroySwapchainImages(*semantic);
}

VkResult mosaicVkGetSwapchainImagesKHR(VkDevice device, VkSwapchainKHR swapchain,
                                       uint32_t* count, VkImage* images) {
    auto semantic = retainSwapchain(swapchain);
    if (!semantic || semantic->device != device || count == nullptr) {
        return kVKErrorInitializationFailed;
    }
    const uint32_t total = static_cast<uint32_t>(semantic->images.size());
    if (images == nullptr) { *count = total; return kVKSuccess; }
    const uint32_t written = std::min(*count, total);
    for (uint32_t index = 0; index < written; ++index) images[index] = semantic->images[index].image;
    *count = written;
    return written < total ? kVKIncomplete : kVKSuccess;
}

VkResult acquireNextImage(VkDevice device, VkSwapchainKHR swapchain,
                          uint64_t timeout, VkSemaphore semaphore, VkFence fence,
                          uint32_t* imageIndex) {
    auto semantic = retainSwapchain(swapchain);
    if (!semantic || semantic->device != device || imageIndex == nullptr) {
        return kVKErrorInitializationFailed;
    }
    if (!swapchainExtentCurrent(*semantic)) return kVKErrorOutOfDateKHR;

    uint32_t selected = UINT32_MAX;
    {
        std::unique_lock lock(stateMutex());
        auto ready = [&] { return semantic->retired || hasAvailableImageLocked(*semantic); };
        if (!ready()) {
            if (timeout == 0) return kVKNotReady;
            if (timeout == std::numeric_limits<uint64_t>::max()) {
                stateCondition().wait(lock, ready);
            } else {
                const uint64_t maxNanoseconds = static_cast<uint64_t>(
                    std::chrono::nanoseconds::max().count());
                const auto duration = std::chrono::nanoseconds(
                    static_cast<std::chrono::nanoseconds::rep>(
                        std::min(timeout, maxNanoseconds)));
                if (!stateCondition().wait_for(lock, duration, ready)) return kVKTimeout;
            }
        }
        if (semantic->retired) return kVKErrorOutOfDateKHR;
        selected = acquireAvailableImageLocked(*semantic);
        if (selected == UINT32_MAX) return kVKTimeout;
    }

    if (!swapchainExtentCurrent(*semantic)) {
        std::lock_guard lock(stateMutex());
        semantic->images[selected].acquired = false;
        stateCondition().notify_all();
        return kVKErrorOutOfDateKHR;
    }
    const VkResult signalResult = submitAcquireSignal(device, semaphore, fence);
    if (signalResult != kVKSuccess) {
        {
            std::lock_guard lock(stateMutex());
            semantic->images[selected].acquired = false;
        }
        stateCondition().notify_all();
        return signalResult;
    }
    *imageIndex = selected;
    return kVKSuccess;
}

VkResult mosaicVkAcquireNextImageKHR(VkDevice device, VkSwapchainKHR swapchain,
                                     uint64_t timeout, VkSemaphore semaphore,
                                     VkFence fence, uint32_t* imageIndex) {
    return acquireNextImage(device, swapchain, timeout, semaphore, fence, imageIndex);
}
VkResult mosaicVkAcquireNextImage2KHR(VkDevice device,
                                      const VkAcquireNextImageInfoKHR* info,
                                      uint32_t* imageIndex) {
    if (info == nullptr || info->sType != kVKStructureTypeAcquireNextImageInfoKHR ||
        info->deviceMask != 1) {
        return kVKErrorInitializationFailed;
    }
    return acquireNextImage(device, info->swapchain, info->timeout,
                            info->semaphore, info->fence, imageIndex);
}

VkResult mosaicVkQueuePresentKHR(VkQueue queue, const VkPresentInfoKHR* presentInfo) {
    if (queue == nullptr || presentInfo == nullptr ||
        presentInfo->sType != kVKStructureTypePresentInfoKHR ||
        presentInfo->swapchainCount == 0 || presentInfo->pSwapchains == nullptr ||
        presentInfo->pImageIndices == nullptr ||
        (presentInfo->waitSemaphoreCount != 0 && presentInfo->pWaitSemaphores == nullptr)) {
        return kVKErrorInitializationFailed;
    }
    const VkDevice queueDevice = deviceForQueue(queue);
    if (queueDevice == nullptr) return kVKErrorInitializationFailed;
    const VkResult waitResult = waitPresentDependencies(
        queue, queueDevice, presentInfo->waitSemaphoreCount, presentInfo->pWaitSemaphores);
    if (waitResult != kVKSuccess) return waitResult;

    VkResult overall = kVKSuccess;
    for (uint32_t entry = 0; entry < presentInfo->swapchainCount; ++entry) {
        auto semantic = retainSwapchain(presentInfo->pSwapchains[entry]);
        VkResult result = kVKSuccess;
        uint32_t imageIndex = presentInfo->pImageIndices[entry];
        uint32_t generation = 0;
        bool releaseImage = false;
        if (!semantic || semantic->device != queueDevice || imageIndex >= semantic->images.size()) {
            result = kVKErrorOutOfDateKHR;
        } else {
            {
                std::lock_guard lock(stateMutex());
                if (semantic->retired || !semantic->images[imageIndex].acquired) {
                    result = semantic->retired ? kVKErrorOutOfDateKHR
                                               : kVKErrorInitializationFailed;
                } else {
                    releaseImage = true;
                    ++semantic->generation;
                    if (semantic->generation == 0) semantic->generation = 1;
                    generation = semantic->generation;
                }
            }
            if (result == kVKSuccess && !swapchainExtentCurrent(*semantic)) {
                result = kVKErrorOutOfDateKHR;
            }
            if (result == kVKSuccess) {
                const bool consumed = MOSAICSharedSurfaceTransportPresentIndexed(
                    semantic->surface->window->windowID(), imageIndex, generation) != 0;
                if (!consumed) result = kVKErrorOutOfDateKHR;
            }
            if (releaseImage) {
                {
                    std::lock_guard lock(stateMutex());
                    semantic->images[imageIndex].acquired = false;
                }
                stateCondition().notify_all();
            }
        }
        if (presentInfo->pResults != nullptr) presentInfo->pResults[entry] = result;
        if (result != kVKSuccess && overall == kVKSuccess) overall = result;
    }
    return overall;
}

void recordQueue(VkDevice device, VkQueue queue) {
    if (device == nullptr || queue == nullptr) return;
    std::lock_guard lock(stateMutex());
    firstQueueByDevice().try_emplace(device, queue);
    deviceByQueue()[queue] = device;
}
void mosaicVkGetDeviceQueue(VkDevice device, uint32_t queueFamilyIndex,
                            uint32_t queueIndex, VkQueue* queue) {
    using Proc = void (*)(VkDevice, uint32_t, uint32_t, VkQueue*);
    if (queue == nullptr) return;
    *queue = nullptr;
    auto proc = providerDeviceFunction<Proc>(device, "vkGetDeviceQueue");
    if (proc == nullptr) return;
    proc(device, queueFamilyIndex, queueIndex, queue);
    recordQueue(device, *queue);
}
void mosaicVkGetDeviceQueue2(VkDevice device, const void* queueInfo, VkQueue* queue) {
    using Proc = void (*)(VkDevice, const void*, VkQueue*);
    if (queue == nullptr) return;
    *queue = nullptr;
    auto proc = providerDeviceFunction<Proc>(device, "vkGetDeviceQueue2");
    if (proc == nullptr) return;
    proc(device, queueInfo, queue);
    recordQueue(device, *queue);
}

void mosaicVkDestroyDevice(VkDevice device, const void* allocator) {
    using Proc = void (*)(VkDevice, const void*);
    if (device == nullptr) return;
    std::vector<std::shared_ptr<SemanticSwapchain>> doomed;
    {
        std::lock_guard lock(stateMutex());
        for (auto it = swapchainMap().begin(); it != swapchainMap().end();) {
            if (it->second->device == device) {
                it->second->retired = true;
                doomed.push_back(it->second);
                it = swapchainMap().erase(it);
            } else {
                ++it;
            }
        }
        firstQueueByDevice().erase(device);
        for (auto it = deviceByQueue().begin(); it != deviceByQueue().end();) {
            if (it->second == device) it = deviceByQueue().erase(it);
            else ++it;
        }
        physicalByDevice().erase(device);
    }
    stateCondition().notify_all();
    for (auto& swapchain : doomed) destroySwapchainImages(*swapchain);
    auto proc = providerDeviceFunction<Proc>(device, "vkDestroyDevice");
    if (proc != nullptr) proc(device, allocator);
}

bool isGlobalSemanticSymbol(std::string_view symbol) noexcept {
    return symbol == "vkEnumerateInstanceExtensionProperties" ||
           symbol == "vkCreateInstance" || symbol == "vkGetInstanceProcAddr";
}
bool isDeviceSemanticSymbol(std::string_view symbol) noexcept {
    constexpr std::array<std::string_view, 10> names = {
        "vkGetDeviceProcAddr", "vkGetDeviceQueue", "vkGetDeviceQueue2", "vkDestroyDevice",
        "vkCreateSwapchainKHR", "vkDestroySwapchainKHR", "vkGetSwapchainImagesKHR",
        "vkAcquireNextImageKHR", "vkAcquireNextImage2KHR", "vkQueuePresentKHR",
    };
    return std::find(names.begin(), names.end(), symbol) != names.end();
}

PFN_vkVoidFunction mosaicVkGetInstanceProcAddr(VkInstance instance, const char* name) {
    if (name == nullptr || name[0] == '\0') return nullptr;
    const std::string_view symbol(name);
    if (void* semantic = resolveAndroidVulkanSemanticSymbol(symbol)) {
        if (instance == nullptr && !isGlobalSemanticSymbol(symbol)) return nullptr;
        PFN_vkVoidFunction result = nullptr;
        std::memcpy(&result, &semantic, sizeof(result));
        return result;
    }
    auto gipa = providerGIPA();
    return gipa != nullptr ? gipa(instance, name) : nullptr;
}

PFN_vkVoidFunction mosaicVkGetDeviceProcAddr(VkDevice device, const char* name) {
    if (device == nullptr || name == nullptr || name[0] == '\0') return nullptr;
    const std::string_view symbol(name);
    if (isDeviceSemanticSymbol(symbol)) {
        if (void* semantic = resolveAndroidVulkanSemanticSymbol(symbol)) {
            PFN_vkVoidFunction result = nullptr;
            std::memcpy(&result, &semantic, sizeof(result));
            return result;
        }
    }
    auto gdpa = providerGDPA();
    return gdpa != nullptr ? gdpa(device, name) : nullptr;
}

}  // namespace

bool isAndroidVulkanSemanticSymbol(std::string_view symbol) noexcept {
    constexpr std::array<std::string_view, 24> kSymbols = {
        "vkEnumerateInstanceExtensionProperties", "vkCreateInstance", "vkDestroyInstance",
        "vkEnumeratePhysicalDevices", "vkCreateDevice", "vkGetInstanceProcAddr",
        "vkGetDeviceProcAddr", "vkGetDeviceQueue", "vkGetDeviceQueue2", "vkDestroyDevice",
        "vkCreateAndroidSurfaceKHR", "vkDestroySurfaceKHR",
        "vkGetPhysicalDeviceSurfaceSupportKHR", "vkGetPhysicalDeviceSurfaceCapabilitiesKHR",
        "vkGetPhysicalDeviceSurfaceCapabilities2KHR", "vkGetPhysicalDeviceSurfaceFormatsKHR",
        "vkGetPhysicalDeviceSurfaceFormats2KHR", "vkGetPhysicalDeviceSurfacePresentModesKHR",
        "vkCreateSwapchainKHR", "vkDestroySwapchainKHR", "vkGetSwapchainImagesKHR",
        "vkAcquireNextImageKHR", "vkAcquireNextImage2KHR", "vkQueuePresentKHR",
    };
    return std::find(kSymbols.begin(), kSymbols.end(), symbol) != kSymbols.end();
}

void* resolveAndroidVulkanSemanticSymbol(std::string_view symbol) noexcept {
    if (symbol.empty() || symbol.find('\0') != std::string_view::npos) return nullptr;
    if (symbol == "vkEnumerateInstanceExtensionProperties") return functionAddress(&mosaicVkEnumerateInstanceExtensionProperties);
    if (symbol == "vkCreateInstance") return functionAddress(&mosaicVkCreateInstance);
    if (symbol == "vkDestroyInstance") return functionAddress(&mosaicVkDestroyInstance);
    if (symbol == "vkEnumeratePhysicalDevices") return functionAddress(&mosaicVkEnumeratePhysicalDevices);
    if (symbol == "vkCreateDevice") return functionAddress(&mosaicVkCreateDevice);
    if (symbol == "vkGetInstanceProcAddr") return functionAddress(&mosaicVkGetInstanceProcAddr);
    if (symbol == "vkGetDeviceProcAddr") return functionAddress(&mosaicVkGetDeviceProcAddr);
    if (symbol == "vkGetDeviceQueue") return functionAddress(&mosaicVkGetDeviceQueue);
    if (symbol == "vkGetDeviceQueue2") return functionAddress(&mosaicVkGetDeviceQueue2);
    if (symbol == "vkDestroyDevice") return functionAddress(&mosaicVkDestroyDevice);
    if (symbol == "vkCreateAndroidSurfaceKHR") return functionAddress(&mosaicVkCreateAndroidSurfaceKHR);
    if (symbol == "vkDestroySurfaceKHR") return functionAddress(&mosaicVkDestroySurfaceKHR);
    if (symbol == "vkGetPhysicalDeviceSurfaceSupportKHR") return functionAddress(&mosaicVkGetPhysicalDeviceSurfaceSupportKHR);
    if (symbol == "vkGetPhysicalDeviceSurfaceCapabilitiesKHR") return functionAddress(&mosaicVkGetPhysicalDeviceSurfaceCapabilitiesKHR);
    if (symbol == "vkGetPhysicalDeviceSurfaceCapabilities2KHR") return functionAddress(&mosaicVkGetPhysicalDeviceSurfaceCapabilities2KHR);
    if (symbol == "vkGetPhysicalDeviceSurfaceFormatsKHR") return functionAddress(&mosaicVkGetPhysicalDeviceSurfaceFormatsKHR);
    if (symbol == "vkGetPhysicalDeviceSurfaceFormats2KHR") return functionAddress(&mosaicVkGetPhysicalDeviceSurfaceFormats2KHR);
    if (symbol == "vkGetPhysicalDeviceSurfacePresentModesKHR") return functionAddress(&mosaicVkGetPhysicalDeviceSurfacePresentModesKHR);
    if (symbol == "vkCreateSwapchainKHR") return functionAddress(&mosaicVkCreateSwapchainKHR);
    if (symbol == "vkDestroySwapchainKHR") return functionAddress(&mosaicVkDestroySwapchainKHR);
    if (symbol == "vkGetSwapchainImagesKHR") return functionAddress(&mosaicVkGetSwapchainImagesKHR);
    if (symbol == "vkAcquireNextImageKHR") return functionAddress(&mosaicVkAcquireNextImageKHR);
    if (symbol == "vkAcquireNextImage2KHR") return functionAddress(&mosaicVkAcquireNextImage2KHR);
    if (symbol == "vkQueuePresentKHR") return functionAddress(&mosaicVkQueuePresentKHR);
    return nullptr;
}

}  // namespace mosaic::android
