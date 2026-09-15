#pragma once

#include <cstdint>
#include <memory>
#include <string_view>
#include <unordered_map>

#include <Arm32State.h>
#include <mosaic/core/Status.h>
#include <mosaic/platform/AudioOutput.h>

namespace mosaic::legacy32 {

class AOT32MemoryArena;
class Legacy32GuestHeap;

class Legacy32AudioQueueRuntime final {
public:
    Legacy32AudioQueueRuntime(AOT32MemoryArena& memory, Legacy32GuestHeap& heap)
        : memory_(memory), heap_(heap) {}
    ~Legacy32AudioQueueRuntime();

    struct CallbackRequest {
        uint32_t target = 0;
        uint32_t userData = 0;
        uint32_t queue = 0;
        uint32_t buffer = 0;
        explicit operator bool() const noexcept { return target != 0U; }
    };

    [[nodiscard]] bool handlesRecipe(std::string_view recipe) const;
    core::Status invoke(std::string_view recipe, Arm32State& state);
    bool pollCallback(CallbackRequest& request);

private:
    struct Queue {
        uint32_t handle = 0;
        uint32_t callback = 0;
        uint32_t userData = 0;
        mosaic::platform::AudioOutputFormat format{};
        std::unique_ptr<mosaic::platform::AudioOutputSink> sink;
        bool started = false;
    };
    struct Buffer {
        uint32_t structure = 0;
        uint32_t data = 0;
        uint32_t capacity = 0;
        uint32_t owner = 0;
        bool inFlight = false;
    };

    core::Status createOutput(Arm32State& state);
    core::Status allocateBuffer(Arm32State& state);
    core::Status enqueueBuffer(Arm32State& state);
    core::Status startQueue(Arm32State& state);
    core::Status disposeQueue(Arm32State& state);

    AOT32MemoryArena& memory_;
    Legacy32GuestHeap& heap_;
    std::unordered_map<uint32_t, Queue> queues_;
    std::unordered_map<uint32_t, Buffer> buffers_;
    uint32_t nextQueueHandle_ = 0xf0ff2000U;
};

}  // namespace mosaic::legacy32
