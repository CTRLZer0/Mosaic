#pragma once

#include <cstdint>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <Arm32State.h>
#include <Legacy32AudioQueueRuntime.h>
#include <mosaic/core/Status.h>

namespace mosaic::legacy32 {

class AOT32MemoryArena;
class Legacy32GuestHeap;

class Legacy32AudioRuntime final {
public:
    Legacy32AudioRuntime(AOT32MemoryArena& memory, Legacy32GuestHeap& heap)
        : memory_(memory), queue_(memory, heap) {}

    using CallbackRequest = Legacy32AudioQueueRuntime::CallbackRequest;

    [[nodiscard]] bool handlesRecipe(std::string_view recipe) const;
    core::Status invokeRecipe(std::string_view recipe, Arm32State& state);
    [[nodiscard]] bool handlesSymbol(std::string_view symbol) const;
    core::Status invokeSymbol(std::string_view symbol, Arm32State& state);
    bool pollCallback(CallbackRequest& request) { return queue_.pollCallback(request); }

private:
    struct ComponentDescription {
        uint32_t type = 0;
        uint32_t subtype = 0;
        uint32_t manufacturer = 0;
        uint32_t flags = 0;
        uint32_t flagsMask = 0;

        bool operator==(const ComponentDescription&) const = default;
    };

    struct Component {
        uint32_t handle = 0;
        ComponentDescription description{};
    };

    struct PropertyKey {
        uint32_t id = 0;
        uint32_t scope = 0;
        uint32_t element = 0;
        bool operator==(const PropertyKey&) const = default;
    };

    struct PropertyKeyHash {
        size_t operator()(const PropertyKey& key) const noexcept;
    };

    struct Unit {
        uint32_t handle = 0;
        uint32_t component = 0;
        bool initialized = false;
        bool started = false;
        std::unordered_map<PropertyKey, std::vector<uint8_t>, PropertyKeyHash> properties;
    };

    core::Status findComponent(Arm32State& state);
    core::Status newInstance(Arm32State& state);
    core::Status disposeInstance(Arm32State& state);
    core::Status setProperty(Arm32State& state);
    core::Status getPropertyInfo(Arm32State& state);
    core::Status getProperty(Arm32State& state);
    core::Status setInitialized(Arm32State& state, bool initialized);
    core::Status setStarted(Arm32State& state, bool started);
    core::Status render(Arm32State& state);

    core::Status readStackU32(const Arm32State& state, uint32_t offset, uint32_t& value) const;
    core::Status readDescription(uint32_t address, ComponentDescription& description) const;

    AOT32MemoryArena& memory_;
    Legacy32AudioQueueRuntime queue_;
    std::unordered_map<uint32_t, Component> components_;
    std::unordered_map<uint32_t, Unit> units_;
    uint32_t nextComponentHandle_ = 0xf0fe2000U;
    uint32_t nextUnitHandle_ = 0xf0fd2000U;
};

}  // namespace mosaic::legacy32
