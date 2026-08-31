/*
 * Mosaic — Android Vulkan WSI semantic bridge implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: implements Android surface/swapchain semantics without SurfaceFlinger
 *         or a runner-local CAMetalLayer. Swapchain images are real MoltenVK
 *         VkImages backed by Mosaic non-global IOSurfaces. The host receives each
 *         IOSurface capability once and presentation sends only index+generation.
 *
 * MoltenVK note: the pinned provider exposes vkUseIOSurfaceMVK() directly. It is
 * deprecated upstream in favour of VK_EXT_metal_objects, but remains useful as
 * a private direct-provider compatibility hook. No guest-visible dependency on
 * that extension is introduced here.
 */
#include <mosaic/android/AndroidVulkanWSI.h>

#include <mosaic/android/AndroidNativeWindowABI.h>
#include <mosaic/graphics/GraphicsBackendC.h>
#include <mosaic/graphics/SharedSurfaceTransport.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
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

constexpr VkResult kVKSuccess = 0;
constexpr VkResult kVKNotReady = 1;
constexpr VkResult kVKTimeout = 2;
constexpr VkResult kVKIncomplete = 5;
constexpr VkResult kVKErrorOutOfHostMemory = -1;
constexpr VkResult kVKErrorInitializationFailed = -3;
constexpr VkResult kVKErrorExtensionNotPresent = -7;
constexpr VkResult kVKSuboptimalKHR = 1000001003;
constexpr VkResult kVKErrorOutOfDateKHR = -1000001004;

constexpr uint32_t kVKStructureTypeInstanceCreateInfo = 1;
constexpr uint32_t kVKStructureTypeSubmitInfo = 4;
constexpr uint32_t kVKStructureTypeMemoryAllocateInfo = 5;
constexpr uint32_t kVKStructureTypeImageCreateInfo = 14;
constexpr uint32_t kVKStructureTypeAndroidSurfaceCreateInfoKHR = 1000008000u;
constexpr uint32_t kVKStructureTypeSwapchainCreateInfoKHR = 1000001000u;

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
constexpr uint32_t kVKImageUsageSampledBit = 0x00000004u;
constexpr uint32_t kVKImageUsageStorageBit = 0x00000008u;
constexpr uint32_t kVKImageUsageColorAttachmentBit = 0x00000010u;
constexpr uint32_t kVKPipelineStageAllCommandsBit = 0x00010000u;

constexpr uint32_t kMinimumSwapchainImages = 2;
constexpr uint32_t kMaximumSwapchainImages = 3;
constexpr uint32_t kMaximumExtent = 8192;
constexpr const char* kAndroidSurfaceExtension = "VK_KHR_android_surface";
constexpr uint32_t kAndroidSurfaceSpecVersion = 6;

struct VkExtent2D { uint32_t width; uint32_t height; };
struct VkExtent3D { uint32_t width; uint32_t height; uint32_t depth; };
struct VkExtensionProperties { char extensionName[256]; uint32_t specVersion; };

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
    std::shared_ptr<AndroidNativeWindow> window;
    uint32_t width = 0;
    uint32_t height = 0;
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
    uint32_t format = kVKFormatB8G8R8A8Unorm;
    uint32_t nextAcquire = 0;
    uint32_t generation = 0;
    std::vector<SwapchainImage> images;
};

std::mutex& stateMutex() {
    static auto* mutex = new std::mutex;
    return *mutex;
}

std::unordered_map<SemanticSurface*, std::shared_ptr<SemanticSurface>>& surfaceMap() {
    static auto* map = new std::unordered_map<SemanticSurface*, std::shared_ptr<SemanticSurface>>;
    return *map;
}

std::unordered_map<SemanticSwapchain*, std::shared_ptr<SemanticSwapchain>>& swapchainMap() {
    static auto* map = new std::unordered_map<SemanticSwapchain*, std::shared_ptr<SemanticSwapchain>>;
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
Function providerFunction(const char* name) noexcept {
    return reinterpret_cast<Function>(
        MOSAICGraphicsResolveBackendSymbol(MOSAICGraphicsBackendMoltenVK, name));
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

uint32_t firstMemoryType(uint32_t bits) noexcept {
    if (bits == 0) return UINT32_MAX;
    for (uint32_t index = 0; index < 32; ++index) {
        if ((bits & (1u << index)) != 0) return index;
    }
    return UINT32_MAX;
}

void destroySwapchainImages(SemanticSwapchain& swapchain) {
    using DestroyImage = void (*)(VkDevice, VkImage, const void*);
    using FreeMemory = void (*)(VkDevice, VkDeviceMemory, const void*);
    auto destroyImage = providerFunction<DestroyImage>("vkDestroyImage");
    auto freeMemory = providerFunction<FreeMemory>("vkFreeMemory");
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

    auto createImage = providerFunction<CreateImage>("vkCreateImage");
    auto useIOSurface = providerFunction<UseIOSurface>("vkUseIOSurfaceMVK");
    auto getRequirements = providerFunction<GetMemoryRequirements>("vkGetImageMemoryRequirements");
    auto allocateMemory = providerFunction<AllocateMemory>("vkAllocateMemory");
    auto bindMemory = providerFunction<BindImageMemory>("vkBindImageMemory");
    auto destroyImage = providerFunction<DestroyImage>("vkDestroyImage");
    auto freeMemory = providerFunction<FreeMemory>("vkFreeMemory");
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
    imageInfo.usage = createInfo.imageUsage | kVKImageUsageColorAttachmentBit;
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
    const uint32_t memoryTypeIndex = firstMemoryType(requirements.memoryTypeBits);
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
        if (freeMemory != nullptr) freeMemory(swapchain.device, memory, swapchain.allocator);
        if (destroyImage != nullptr) destroyImage(swapchain.device, image, swapchain.allocator);
        return kVKErrorInitializationFailed;
    }

    out.image = image;
    out.memory = memory;
    out.surface = std::move(shared);
    return kVKSuccess;
}

VkQueue firstQueue(VkDevice device) {
    std::lock_guard lock(stateMutex());
    const auto it = firstQueueByDevice().find(device);
    return it == firstQueueByDevice().end() ? nullptr : it->second;
}

VkResult submitAcquireSignal(VkDevice device, VkSemaphore semaphore, VkFence fence) {
    if (semaphore == 0 && fence == 0) return kVKSuccess;
    VkQueue queue = firstQueue(device);
    if (queue == nullptr) return kVKNotReady;
    using QueueSubmit = VkResult (*)(VkQueue, uint32_t, const VkSubmitInfo*, VkFence);
    auto queueSubmit = providerFunction<QueueSubmit>("vkQueueSubmit");
    if (queueSubmit == nullptr) return kVKErrorInitializationFailed;

    VkSubmitInfo submit{};
    submit.sType = kVKStructureTypeSubmitInfo;
    submit.signalSemaphoreCount = semaphore != 0 ? 1u : 0u;
    submit.pSignalSemaphores = semaphore != 0 ? &semaphore : nullptr;
    return queueSubmit(queue, 1, &submit, fence);
}

VkResult waitPresentDependencies(VkQueue queue,
                                 uint32_t waitCount,
                                 const VkSemaphore* waits) {
    using QueueSubmit = VkResult (*)(VkQueue, uint32_t, const VkSubmitInfo*, VkFence);
    using QueueWaitIdle = VkResult (*)(VkQueue);
    auto queueSubmit = providerFunction<QueueSubmit>("vkQueueSubmit");
    auto waitIdle = providerFunction<QueueWaitIdle>("vkQueueWaitIdle");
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

VkResult mosaicVkEnumerateInstanceExtensionProperties(const char* layerName,
                                                       uint32_t* count,
                                                       VkExtensionProperties* properties) {
    using Proc = VkResult (*)(const char*, uint32_t*, VkExtensionProperties*);
    auto proc = providerFunction<Proc>("vkEnumerateInstanceExtensionProperties");
    if (count == nullptr || proc == nullptr) return kVKErrorInitializationFailed;
    if (layerName != nullptr) return proc(layerName, count, properties);

    uint32_t providerCount = 0;
    VkResult result = proc(nullptr, &providerCount, nullptr);
    if (result != kVKSuccess) return result;
    const uint32_t total = providerCount + 1u;
    if (properties == nullptr) {
        *count = total;
        return kVKSuccess;
    }

    const uint32_t capacity = *count;
    std::vector<VkExtensionProperties> provider(providerCount);
    if (providerCount != 0) {
        uint32_t fetched = providerCount;
        result = proc(nullptr, &fetched, provider.data());
        if (result != kVKSuccess && result != kVKIncomplete) return result;
        providerCount = std::min(providerCount, fetched);
    }

    uint32_t written = 0;
    for (; written < capacity && written < providerCount; ++written) {
        properties[written] = provider[written];
    }
    if (written < capacity) {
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
    auto proc = providerFunction<Proc>("vkCreateInstance");
    if (proc == nullptr || createInfo == nullptr || instance == nullptr ||
        createInfo->sType != kVKStructureTypeInstanceCreateInfo) {
        if (instance != nullptr) *instance = nullptr;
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

VkResult mosaicVkCreateAndroidSurfaceKHR(VkInstance,
                                         const VkAndroidSurfaceCreateInfoKHR* createInfo,
                                         const void*,
                                         VkSurfaceKHR* surface) {
    if (surface == nullptr) return kVKErrorInitializationFailed;
    *surface = 0;
    if (createInfo == nullptr || createInfo->sType != kVKStructureTypeAndroidSurfaceCreateInfoKHR ||
        createInfo->window == nullptr) {
        return kVKErrorInitializationFailed;
    }
    auto nativeWindow = androidNativeWindowRetainResolved(
        static_cast<AndroidNativeWindowRef*>(createInfo->window));
    if (!nativeWindow) return kVKErrorInitializationFailed;

    auto semantic = std::make_shared<SemanticSurface>();
    semantic->width = nativeWindow->width();
    semantic->height = nativeWindow->height();
    semantic->window = std::move(nativeWindow);
    if (!validExtent(semantic->width, semantic->height)) return kVKErrorInitializationFailed;
    SemanticSurface* key = semantic.get();
    {
        std::lock_guard lock(stateMutex());
        surfaceMap().emplace(key, semantic);
    }
    *surface = surfaceHandle(key);
    return kVKSuccess;
}

void mosaicVkDestroySurfaceKHR(VkInstance, VkSurfaceKHR surface, const void*) {
    auto* key = reinterpret_cast<SemanticSurface*>(static_cast<uintptr_t>(surface));
    std::lock_guard lock(stateMutex());
    surfaceMap().erase(key);
}

VkResult mosaicVkGetPhysicalDeviceSurfaceSupportKHR(VkPhysicalDevice,
                                                     uint32_t,
                                                     VkSurfaceKHR surface,
                                                     VkBool32* supported) {
    if (supported == nullptr) return kVKErrorInitializationFailed;
    *supported = retainSurface(surface) ? 1u : 0u;
    return retainSurface(surface) ? kVKSuccess : kVKErrorInitializationFailed;
}

VkResult fillSurfaceCapabilities(VkSurfaceKHR surface, VkSurfaceCapabilitiesKHR* capabilities) {
    auto semantic = retainSurface(surface);
    if (!semantic || capabilities == nullptr) return kVKErrorInitializationFailed;
    const uint32_t width = semantic->window->width();
    const uint32_t height = semantic->window->height();
    if (!validExtent(width, height)) return kVKErrorOutOfDateKHR;
    capabilities->minImageCount = kMinimumSwapchainImages;
    capabilities->maxImageCount = kMaximumSwapchainImages;
    capabilities->currentExtent = {width, height};
    capabilities->minImageExtent = {width, height};
    capabilities->maxImageExtent = {width, height};
    capabilities->maxImageArrayLayers = 1;
    capabilities->supportedTransforms = kVKSurfaceTransformIdentityBitKHR;
    capabilities->currentTransform = kVKSurfaceTransformIdentityBitKHR;
    capabilities->supportedCompositeAlpha = kVKCompositeAlphaOpaqueBitKHR;
    capabilities->supportedUsageFlags = kVKImageUsageTransferSrcBit |
        kVKImageUsageTransferDstBit | kVKImageUsageSampledBit |
        kVKImageUsageStorageBit | kVKImageUsageColorAttachmentBit;
    return kVKSuccess;
}

VkResult mosaicVkGetPhysicalDeviceSurfaceCapabilitiesKHR(VkPhysicalDevice,
                                                          VkSurfaceKHR surface,
                                                          VkSurfaceCapabilitiesKHR* capabilities) {
    return fillSurfaceCapabilities(surface, capabilities);
}

VkResult mosaicVkGetPhysicalDeviceSurfaceCapabilities2KHR(
    VkPhysicalDevice,
    const VkPhysicalDeviceSurfaceInfo2KHR* info,
    VkSurfaceCapabilities2KHR* capabilities) {
    if (info == nullptr || capabilities == nullptr) return kVKErrorInitializationFailed;
    return fillSurfaceCapabilities(info->surface, &capabilities->surfaceCapabilities);
}

VkResult mosaicVkGetPhysicalDeviceSurfaceFormatsKHR(VkPhysicalDevice,
                                                     VkSurfaceKHR surface,
                                                     uint32_t* count,
                                                     VkSurfaceFormatKHR* formats) {
    if (!retainSurface(surface) || count == nullptr) return kVKErrorInitializationFailed;
    if (formats == nullptr) { *count = 1; return kVKSuccess; }
    const uint32_t capacity = *count;
    *count = capacity > 0 ? 1u : 0u;
    if (capacity == 0) return kVKIncomplete;
    formats[0] = {kVKFormatB8G8R8A8Unorm, kVKColorSpaceSRGBNonlinearKHR};
    return kVKSuccess;
}

VkResult mosaicVkGetPhysicalDeviceSurfaceFormats2KHR(
    VkPhysicalDevice,
    const VkPhysicalDeviceSurfaceInfo2KHR* info,
    uint32_t* count,
    VkSurfaceFormat2KHR* formats) {
    if (info == nullptr || !retainSurface(info->surface) || count == nullptr) {
        return kVKErrorInitializationFailed;
    }
    if (formats == nullptr) { *count = 1; return kVKSuccess; }
    const uint32_t capacity = *count;
    *count = capacity > 0 ? 1u : 0u;
    if (capacity == 0) return kVKIncomplete;
    formats[0].surfaceFormat = {kVKFormatB8G8R8A8Unorm, kVKColorSpaceSRGBNonlinearKHR};
    return kVKSuccess;
}

VkResult mosaicVkGetPhysicalDeviceSurfacePresentModesKHR(VkPhysicalDevice,
                                                          VkSurfaceKHR surface,
                                                          uint32_t* count,
                                                          uint32_t* modes) {
    if (!retainSurface(surface) || count == nullptr) return kVKErrorInitializationFailed;
    if (modes == nullptr) { *count = 1; return kVKSuccess; }
    const uint32_t capacity = *count;
    *count = capacity > 0 ? 1u : 0u;
    if (capacity == 0) return kVKIncomplete;
    modes[0] = kVKPresentModeFIFOKHR;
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
    auto surface = retainSurface(createInfo->surface);
    if (!surface) return kVKErrorInitializationFailed;
    if (createInfo->imageFormat != kVKFormatB8G8R8A8Unorm ||
        createInfo->imageColorSpace != kVKColorSpaceSRGBNonlinearKHR ||
        createInfo->imageArrayLayers != 1 || createInfo->presentMode != kVKPresentModeFIFOKHR ||
        createInfo->minImageCount < kMinimumSwapchainImages ||
        createInfo->minImageCount > kMaximumSwapchainImages) {
        return kVKErrorInitializationFailed;
    }
    const uint32_t width = surface->window->width();
    const uint32_t height = surface->window->height();
    if (createInfo->imageExtent.width != width || createInfo->imageExtent.height != height) {
        return kVKErrorOutOfDateKHR;
    }
    if (createInfo->oldSwapchain != 0 && !retainSwapchain(createInfo->oldSwapchain)) {
        return kVKErrorInitializationFailed;
    }

    auto semantic = std::make_shared<SemanticSwapchain>();
    semantic->device = device;
    semantic->surface = std::move(surface);
    semantic->allocator = allocator;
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
    }
    *swapchain = swapchainHandle(key);
    return kVKSuccess;
}

void mosaicVkDestroySwapchainKHR(VkDevice device,
                                 VkSwapchainKHR swapchain,
                                 const void*) {
    auto semantic = retainSwapchain(swapchain);
    if (!semantic || semantic->device != device) return;
    {
        std::lock_guard lock(stateMutex());
        swapchainMap().erase(semantic.get());
    }
    destroySwapchainImages(*semantic);
}

VkResult mosaicVkGetSwapchainImagesKHR(VkDevice device,
                                       VkSwapchainKHR swapchain,
                                       uint32_t* count,
                                       VkImage* images) {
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

VkResult acquireNextImage(VkDevice device,
                          VkSwapchainKHR swapchain,
                          uint64_t timeout,
                          VkSemaphore semaphore,
                          VkFence fence,
                          uint32_t* imageIndex) {
    auto semantic = retainSwapchain(swapchain);
    if (!semantic || semantic->device != device || imageIndex == nullptr) {
        return kVKErrorInitializationFailed;
    }

    uint32_t selected = UINT32_MAX;
    {
        std::lock_guard lock(stateMutex());
        const uint32_t count = static_cast<uint32_t>(semantic->images.size());
        for (uint32_t offset = 0; offset < count; ++offset) {
            const uint32_t candidate = (semantic->nextAcquire + offset) % count;
            if (!semantic->images[candidate].acquired) {
                semantic->images[candidate].acquired = true;
                semantic->nextAcquire = (candidate + 1u) % count;
                selected = candidate;
                break;
            }
        }
    }
    if (selected == UINT32_MAX) return timeout == 0 ? kVKNotReady : kVKTimeout;

    const VkResult signalResult = submitAcquireSignal(device, semaphore, fence);
    if (signalResult != kVKSuccess) {
        std::lock_guard lock(stateMutex());
        semantic->images[selected].acquired = false;
        return signalResult;
    }
    *imageIndex = selected;
    return kVKSuccess;
}

VkResult mosaicVkAcquireNextImageKHR(VkDevice device,
                                     VkSwapchainKHR swapchain,
                                     uint64_t timeout,
                                     VkSemaphore semaphore,
                                     VkFence fence,
                                     uint32_t* imageIndex) {
    return acquireNextImage(device, swapchain, timeout, semaphore, fence, imageIndex);
}

VkResult mosaicVkAcquireNextImage2KHR(VkDevice device,
                                      const VkAcquireNextImageInfoKHR* info,
                                      uint32_t* imageIndex) {
    if (info == nullptr) return kVKErrorInitializationFailed;
    return acquireNextImage(device, info->swapchain, info->timeout,
                            info->semaphore, info->fence, imageIndex);
}

VkResult mosaicVkQueuePresentKHR(VkQueue queue, const VkPresentInfoKHR* presentInfo) {
    if (queue == nullptr || presentInfo == nullptr || presentInfo->swapchainCount == 0 ||
        presentInfo->pSwapchains == nullptr || presentInfo->pImageIndices == nullptr) {
        return kVKErrorInitializationFailed;
    }

    const VkResult waitResult = waitPresentDependencies(
        queue, presentInfo->waitSemaphoreCount, presentInfo->pWaitSemaphores);
    if (waitResult != kVKSuccess) return waitResult;

    VkResult overall = kVKSuccess;
    for (uint32_t entry = 0; entry < presentInfo->swapchainCount; ++entry) {
        auto semantic = retainSwapchain(presentInfo->pSwapchains[entry]);
        VkResult result = kVKSuccess;
        if (!semantic || presentInfo->pImageIndices[entry] >= semantic->images.size()) {
            result = kVKErrorOutOfDateKHR;
        } else {
            const uint32_t imageIndex = presentInfo->pImageIndices[entry];
            bool acquired = false;
            {
                std::lock_guard lock(stateMutex());
                acquired = semantic->images[imageIndex].acquired;
            }
            if (!acquired) {
                result = kVKErrorInitializationFailed;
            } else {
                ++semantic->generation;
                if (semantic->generation == 0) semantic->generation = 1;
                const bool consumed = MOSAICSharedSurfaceTransportPresentIndexed(
                    semantic->surface->window->windowID(), imageIndex, semantic->generation) != 0;
                result = consumed ? kVKSuccess : kVKErrorOutOfDateKHR;
                if (consumed) {
                    std::lock_guard lock(stateMutex());
                    semantic->images[imageIndex].acquired = false;
                }
            }
        }
        if (presentInfo->pResults != nullptr) presentInfo->pResults[entry] = result;
        if (result != kVKSuccess && overall == kVKSuccess) overall = result;
    }
    return overall;
}

void mosaicVkGetDeviceQueue(VkDevice device,
                            uint32_t queueFamilyIndex,
                            uint32_t queueIndex,
                            VkQueue* queue) {
    using Proc = void (*)(VkDevice, uint32_t, uint32_t, VkQueue*);
    auto proc = providerFunction<Proc>("vkGetDeviceQueue");
    if (queue == nullptr) return;
    *queue = nullptr;
    if (proc == nullptr) return;
    proc(device, queueFamilyIndex, queueIndex, queue);
    if (*queue != nullptr) {
        std::lock_guard lock(stateMutex());
        firstQueueByDevice().try_emplace(device, *queue);
        deviceByQueue()[*queue] = device;
    }
}

void mosaicVkGetDeviceQueue2(VkDevice device, const void* queueInfo, VkQueue* queue) {
    using Proc = void (*)(VkDevice, const void*, VkQueue*);
    auto proc = providerFunction<Proc>("vkGetDeviceQueue2");
    if (queue == nullptr) return;
    *queue = nullptr;
    if (proc == nullptr) return;
    proc(device, queueInfo, queue);
    if (*queue != nullptr) {
        std::lock_guard lock(stateMutex());
        firstQueueByDevice().try_emplace(device, *queue);
        deviceByQueue()[*queue] = device;
    }
}

void mosaicVkDestroyDevice(VkDevice device, const void* allocator) {
    using Proc = void (*)(VkDevice, const void*);
    std::vector<std::shared_ptr<SemanticSwapchain>> doomed;
    {
        std::lock_guard lock(stateMutex());
        for (auto it = swapchainMap().begin(); it != swapchainMap().end();) {
            if (it->second->device == device) {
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
    }
    for (auto& swapchain : doomed) destroySwapchainImages(*swapchain);
    auto proc = providerFunction<Proc>("vkDestroyDevice");
    if (proc != nullptr) proc(device, allocator);
}

PFN_vkVoidFunction mosaicVkGetInstanceProcAddr(VkInstance instance, const char* name) {
    if (name == nullptr || name[0] == '\0') return nullptr;
    if (void* semantic = resolveAndroidVulkanSemanticSymbol(name)) {
        PFN_vkVoidFunction result = nullptr;
        std::memcpy(&result, &semantic, sizeof(result));
        return result;
    }
    using GIPA = PFN_vkVoidFunction (*)(VkInstance, const char*);
    auto gipa = providerFunction<GIPA>("vkGetInstanceProcAddr");
    return gipa != nullptr ? gipa(instance, name) : nullptr;
}

PFN_vkVoidFunction mosaicVkGetDeviceProcAddr(VkDevice device, const char* name) {
    if (device == nullptr || name == nullptr || name[0] == '\0') return nullptr;
    if (void* semantic = resolveAndroidVulkanSemanticSymbol(name)) {
        PFN_vkVoidFunction result = nullptr;
        std::memcpy(&result, &semantic, sizeof(result));
        return result;
    }
    using GDPA = PFN_vkVoidFunction (*)(VkDevice, const char*);
    auto gdpa = providerFunction<GDPA>("vkGetDeviceProcAddr");
    return gdpa != nullptr ? gdpa(device, name) : nullptr;
}

}  // namespace

bool isAndroidVulkanSemanticSymbol(std::string_view symbol) noexcept {
    constexpr std::array<std::string_view, 20> kSymbols = {
        "vkEnumerateInstanceExtensionProperties",
        "vkCreateInstance",
        "vkGetInstanceProcAddr",
        "vkGetDeviceProcAddr",
        "vkGetDeviceQueue",
        "vkGetDeviceQueue2",
        "vkDestroyDevice",
        "vkCreateAndroidSurfaceKHR",
        "vkDestroySurfaceKHR",
        "vkGetPhysicalDeviceSurfaceSupportKHR",
        "vkGetPhysicalDeviceSurfaceCapabilitiesKHR",
        "vkGetPhysicalDeviceSurfaceCapabilities2KHR",
        "vkGetPhysicalDeviceSurfaceFormatsKHR",
        "vkGetPhysicalDeviceSurfaceFormats2KHR",
        "vkGetPhysicalDeviceSurfacePresentModesKHR",
        "vkCreateSwapchainKHR",
        "vkDestroySwapchainKHR",
        "vkGetSwapchainImagesKHR",
        "vkAcquireNextImageKHR",
        "vkQueuePresentKHR",
    };
    if (symbol == "vkAcquireNextImage2KHR") return true;
    return std::find(kSymbols.begin(), kSymbols.end(), symbol) != kSymbols.end();
}

void* resolveAndroidVulkanSemanticSymbol(std::string_view symbol) noexcept {
    if (symbol.empty() || symbol.find('\0') != std::string_view::npos) return nullptr;
    if (symbol == "vkEnumerateInstanceExtensionProperties") return functionAddress(&mosaicVkEnumerateInstanceExtensionProperties);
    if (symbol == "vkCreateInstance") return functionAddress(&mosaicVkCreateInstance);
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
