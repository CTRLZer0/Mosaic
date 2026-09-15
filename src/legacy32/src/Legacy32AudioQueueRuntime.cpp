#include <Legacy32AudioQueueRuntime.h>

#include <AOT32MemoryArena.h>
#include <Legacy32GuestHeap.h>

#include <array>
#include <bit>
#include <cstring>
#include <limits>
#include <span>
#include <string>
#include <vector>

namespace mosaic::legacy32 {
namespace {

constexpr uint32_t kLinearPCM = 0x6c70636dU; // 'lpcm'
constexpr uint32_t kFlagFloat = 1U << 0U;
constexpr uint32_t kFlagBigEndian = 1U << 1U;
constexpr uint32_t kFlagSignedInteger = 1U << 2U;
constexpr uint32_t kFlagNonInterleaved = 1U << 5U;
constexpr uint32_t kBufferStructureSize = 28U;
constexpr int32_t kParamError = -50;

uint32_t decodeU32(const std::array<uint8_t, 4>& bytes) {
    return static_cast<uint32_t>(bytes[0]) |
           (static_cast<uint32_t>(bytes[1]) << 8U) |
           (static_cast<uint32_t>(bytes[2]) << 16U) |
           (static_cast<uint32_t>(bytes[3]) << 24U);
}

uint64_t decodeU64(const std::array<uint8_t, 8>& bytes) {
    uint64_t value = 0;
    for (size_t index = 0; index < bytes.size(); ++index)
        value |= static_cast<uint64_t>(bytes[index]) << (index * 8U);
    return value;
}

core::Status readU32(const AOT32MemoryArena& memory, uint32_t address, uint32_t& value) {
    std::array<uint8_t, 4> bytes{};
    auto status = memory.read(address, bytes);
    if (status) value = decodeU32(bytes);
    return status;
}

core::Status writeU32(AOT32MemoryArena& memory, uint32_t address, uint32_t value) {
    const std::array<uint8_t, 4> bytes{{
        static_cast<uint8_t>(value), static_cast<uint8_t>(value >> 8U),
        static_cast<uint8_t>(value >> 16U), static_cast<uint8_t>(value >> 24U)}};
    return memory.write(address, bytes);
}

core::Status readDouble(const AOT32MemoryArena& memory, uint32_t address, double& value) {
    std::array<uint8_t, 8> bytes{};
    auto status = memory.read(address, bytes);
    if (!status) return status;
    value = std::bit_cast<double>(decodeU64(bytes));
    return core::Status::ok();
}

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidArgument, message);
}

}  // namespace

Legacy32AudioQueueRuntime::~Legacy32AudioQueueRuntime() {
    for (auto& [handle, queue] : queues_) {
        (void)handle;
        if (queue.sink) queue.sink->stop();
    }
}

bool Legacy32AudioQueueRuntime::handlesRecipe(std::string_view recipe) const {
    return recipe == "audio-queue-create-output" ||
           recipe == "audio-queue-allocate-buffer" ||
           recipe == "audio-queue-enqueue-buffer" ||
           recipe == "audio-queue-start" || recipe == "audio-queue-dispose";
}

core::Status Legacy32AudioQueueRuntime::invoke(std::string_view recipe, Arm32State& state) {
    if (recipe == "audio-queue-create-output") return createOutput(state);
    if (recipe == "audio-queue-allocate-buffer") return allocateBuffer(state);
    if (recipe == "audio-queue-enqueue-buffer") return enqueueBuffer(state);
    if (recipe == "audio-queue-start") return startQueue(state);
    if (recipe == "audio-queue-dispose") return disposeQueue(state);
    return core::Status::error(core::StatusCode::Unsupported,
                               "unsupported Legacy32 audio queue recipe");
}

core::Status Legacy32AudioQueueRuntime::createOutput(Arm32State& state) {
    const uint32_t formatAddress = state.r[0];
    const uint32_t callback = state.r[1];
    const uint32_t userData = state.r[2];
    uint32_t outputPointer = 0;
    auto status = readU32(memory_, state.sp + 8U, outputPointer);
    if (!status) return status;
    if (formatAddress == 0U || callback == 0U || outputPointer == 0U) {
        state.r[0] = static_cast<uint32_t>(kParamError);
        return core::Status::ok();
    }
    status = memory_.validate(callback & ~uint32_t{1U}, 2U, MemoryAccess::Execute);
    if (!status) return invalid("Legacy32 AudioQueue callback is not executable guest code");

    mosaic::platform::AudioOutputFormat format;
    uint32_t formatId = 0, flags = 0, bytesPerPacket = 0, framesPerPacket = 0;
    uint32_t bytesPerFrame = 0, channels = 0, bitsPerChannel = 0;
    status = readDouble(memory_, formatAddress, format.sampleRate);
    if (!status) return status;
    for (auto [offset, destination] : std::array<std::pair<uint32_t, uint32_t*>, 7>{{
             {8U, &formatId}, {12U, &flags}, {16U, &bytesPerPacket},
             {20U, &framesPerPacket}, {24U, &bytesPerFrame}, {28U, &channels},
             {32U, &bitsPerChannel}}}) {
        status = readU32(memory_, formatAddress + offset, *destination);
        if (!status) return status;
    }
    if (formatId != kLinearPCM || !(format.sampleRate > 0.0) || channels == 0U ||
        bytesPerFrame == 0U || bitsPerChannel == 0U ||
        (flags & kFlagNonInterleaved) != 0U) {
        state.r[0] = static_cast<uint32_t>(kParamError);
        return core::Status::ok();
    }
    format.channels = channels;
    format.bytesPerFrame = bytesPerFrame;
    format.framesPerPacket = framesPerPacket == 0U ? 1U : framesPerPacket;
    format.bytesPerPacket = bytesPerPacket == 0U
        ? bytesPerFrame * format.framesPerPacket : bytesPerPacket;
    format.bitsPerChannel = bitsPerChannel;
    format.floatingPoint = (flags & kFlagFloat) != 0U;
    format.signedInteger = (flags & kFlagSignedInteger) != 0U;
    format.bigEndian = (flags & kFlagBigEndian) != 0U;
    format.interleaved = true;

    if (nextQueueHandle_ < 0xf0ff1000U)
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "Legacy32 AudioQueue handle range exhausted");
    auto sink = mosaic::platform::createAudioOutputSink();
    status = sink->open(format);
    if (!status) return status;
    Queue queue;
    queue.handle = nextQueueHandle_;
    queue.callback = callback;
    queue.userData = userData;
    queue.format = format;
    queue.sink = std::move(sink);
    nextQueueHandle_ -= 4U;
    const uint32_t handle = queue.handle;
    queues_.emplace(handle, std::move(queue));
    status = writeU32(memory_, outputPointer, handle);
    if (!status) {
        queues_.erase(handle);
        return status;
    }
    state.r[0] = 0U;
    return core::Status::ok();
}

core::Status Legacy32AudioQueueRuntime::allocateBuffer(Arm32State& state) {
    const uint32_t queueHandle = state.r[0];
    const uint32_t capacity = state.r[1];
    const uint32_t outputPointer = state.r[2];
    if (!queues_.contains(queueHandle) || capacity == 0U || outputPointer == 0U) {
        state.r[0] = static_cast<uint32_t>(kParamError);
        return core::Status::ok();
    }
    uint32_t structure = 0U, data = 0U;
    auto status = heap_.allocateZeroed(1U, kBufferStructureSize, structure);
    if (!status) return status;
    status = heap_.allocateZeroed(1U, capacity, data);
    if (!status) {
        (void)heap_.deallocate(structure);
        return status;
    }
    status = writeU32(memory_, structure + 0U, capacity);
    if (status) status = writeU32(memory_, structure + 4U, data);
    if (status) status = writeU32(memory_, outputPointer, structure);
    if (!status) {
        (void)heap_.deallocate(data);
        (void)heap_.deallocate(structure);
        return status;
    }
    buffers_[structure] = Buffer{structure, data, capacity, queueHandle, false};
    state.r[0] = 0U;
    return core::Status::ok();
}

core::Status Legacy32AudioQueueRuntime::enqueueBuffer(Arm32State& state) {
    const uint32_t queueHandle = state.r[0];
    const uint32_t bufferAddress = state.r[1];
    auto queue = queues_.find(queueHandle);
    auto buffer = buffers_.find(bufferAddress);
    if (queue == queues_.end() || buffer == buffers_.end() ||
        buffer->second.owner != queueHandle || buffer->second.inFlight) {
        state.r[0] = static_cast<uint32_t>(kParamError);
        return core::Status::ok();
    }
    uint32_t byteSize = 0U;
    auto status = readU32(memory_, bufferAddress + 8U, byteSize);
    if (!status) return status;
    if (byteSize > buffer->second.capacity) return invalid("Legacy32 AudioQueue buffer size exceeds capacity");
    if (byteSize != 0U) {
        status = memory_.validate(buffer->second.data, byteSize, MemoryAccess::Read);
        if (!status) return status;
        status = queue->second.sink->submit(
            std::span<const uint8_t>(memory_.base() + buffer->second.data, byteSize),
            bufferAddress);
        if (!status) return status;
        buffer->second.inFlight = true;
    }
    state.r[0] = 0U;
    return core::Status::ok();
}

core::Status Legacy32AudioQueueRuntime::startQueue(Arm32State& state) {
    const auto queue = queues_.find(state.r[0]);
    if (queue == queues_.end()) {
        state.r[0] = static_cast<uint32_t>(kParamError);
        return core::Status::ok();
    }
    auto status = queue->second.sink->start();
    if (!status) return status;
    queue->second.started = true;
    state.r[0] = 0U;
    return core::Status::ok();
}


bool Legacy32AudioQueueRuntime::pollCallback(CallbackRequest& request) {
    request = {};
    for (auto& [handle, queue] : queues_) {
        if (!queue.started || !queue.sink) continue;
        uint64_t token = 0;
        while (queue.sink->pollCompleted(token)) {
            if (token > std::numeric_limits<uint32_t>::max()) continue;
            const uint32_t bufferAddress = static_cast<uint32_t>(token);
            const auto buffer = buffers_.find(bufferAddress);
            if (buffer == buffers_.end() || buffer->second.owner != handle ||
                !buffer->second.inFlight) {
                continue;
            }
            buffer->second.inFlight = false;
            request.target = queue.callback;
            request.userData = queue.userData;
            request.queue = handle;
            request.buffer = bufferAddress;
            return true;
        }
    }
    return false;
}

core::Status Legacy32AudioQueueRuntime::disposeQueue(Arm32State& state) {
    const uint32_t handle = state.r[0];
    const auto queue = queues_.find(handle);
    if (queue == queues_.end()) {
        state.r[0] = static_cast<uint32_t>(kParamError);
        return core::Status::ok();
    }
    if (queue->second.sink) queue->second.sink->stop();
    std::vector<uint32_t> owned;
    for (const auto& [address, buffer] : buffers_)
        if (buffer.owner == handle) owned.push_back(address);
    for (uint32_t address : owned) {
        const Buffer buffer = buffers_.at(address);
        auto status = heap_.deallocate(buffer.data);
        if (!status) return status;
        status = heap_.deallocate(buffer.structure);
        if (!status) return status;
        buffers_.erase(address);
    }
    queues_.erase(queue);
    state.r[0] = 0U;
    return core::Status::ok();
}

}  // namespace mosaic::legacy32
