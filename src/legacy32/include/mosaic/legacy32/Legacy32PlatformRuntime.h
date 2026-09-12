#pragma once

#include <memory>
#include <string>

#include <mosaic/legacy32/AOT32ExternalRuntime.h>
#include <mosaic/legacy32/AOT32MemoryArena.h>
#include <mosaic/legacy32/Dyld32ImageSetLoader.h>
#include <mosaic/legacy32/Dyld32PlatformImports.h>
#include <mosaic/legacy32/Legacy32GuestHeap.h>
#include <mosaic/legacy32/ObjC32ABICatalog.h>
#include <mosaic/legacy32/ObjC32HostRuntime.h>
#include <mosaic/legacy32/ObjC32ProxyRegistry.h>

namespace mosaic::legacy32 {

core::Status buildLegacy32ObjCCatalog(const GuestAddressSpace& memory,
                                      const Dyld32LoadedImageSet& images,
                                      ObjC32ABICatalog& catalog);

class Legacy32PlatformRuntime final : public AOT32ExternalRuntime {
public:
    Legacy32PlatformRuntime(const Dyld32PlatformImportRegistry& imports,
                            AOT32MemoryArena& memory,
                            std::unique_ptr<ObjC32HostRuntime> objcRuntime,
                            ObjC32ABICatalog objcCatalog = {});

    bool ownsTarget(uint32_t guestAddress) const override;
    core::Status invoke(uint32_t guestAddress, Arm32State& state) override;

    [[nodiscard]] size_t proxyCount() const { return proxies_.size(); }

private:
    core::Status invokeObjectiveC(std::string_view symbol, Arm32State& state);
    core::Status invokeMessageSend(bool structureReturn, Arm32State& state);
    core::Status invokeLibSystem(std::string_view symbol, Arm32State& state);

    core::Status resolveReceiver(uint32_t guestValue, uintptr_t& hostValue,
                                 ObjC32ProxyKind& kind);
    core::Status resolveSelectorName(uint32_t guestValue, std::string& name);
    core::Status proxyForHost(uintptr_t hostValue, ObjC32ProxyKind kind,
                              uint32_t& guestValue);

    const Dyld32PlatformImportRegistry& imports_;
    AOT32MemoryArena& memory_;
    std::unique_ptr<ObjC32HostRuntime> objcRuntime_;
    ObjC32ABICatalog objcCatalog_;
    ObjC32ProxyRegistry proxies_;
    Legacy32GuestHeap heap_;
    uint32_t nextProxy_ = 0xf8000000U;
};

}  // namespace mosaic::legacy32
