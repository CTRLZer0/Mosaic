#include <Legacy32AudioRuntime.h>

#include <AOT32MemoryArena.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <span>

namespace mosaic::legacy32 {
namespace {

constexpr int32_t kParamError = -50;
constexpr uint32_t kComponentFloor = 0xf0fe1000U;
constexpr uint32_t kUnitFloor = 0xf0fd1000U;

uint32_t decodeU32(std::span<const uint8_t> bytes) {
    uint32_t value = 0;
    for (size_t i = 0; i < std::min<size_t>(4U, bytes.size()); ++i)
        value |= static_cast<uint32_t>(bytes[i]) << (i * 8U);
    return value;
}

core::Status invalid(std::string_view message) {
    return core::Status::error(core::StatusCode::InvalidArgument, message);
}

core::Status writeU32(AOT32MemoryArena& memory, uint32_t address, uint32_t value) {
    const std::array<uint8_t, 4> bytes{{
        static_cast<uint8_t>(value), static_cast<uint8_t>(value >> 8U),
        static_cast<uint8_t>(value >> 16U), static_cast<uint8_t>(value >> 24U)}};
    return memory.write(address, bytes);
}

core::Status writeByte(AOT32MemoryArena& memory, uint32_t address, uint8_t value) {
    const std::array<uint8_t, 1> bytes{{value}};
    return memory.write(address, bytes);
}

void setOSStatus(Arm32State& state, int32_t value) {
    state.r[0] = static_cast<uint32_t>(value);
}

}  // namespace

size_t Legacy32AudioRuntime::PropertyKeyHash::operator()(const PropertyKey& key) const noexcept {
    size_t value = static_cast<size_t>(key.id);
    value ^= static_cast<size_t>(key.scope) + 0x9e3779b9U + (value << 6U) + (value >> 2U);
    value ^= static_cast<size_t>(key.element) + 0x9e3779b9U + (value << 6U) + (value >> 2U);
    return value;
}

bool Legacy32AudioRuntime::handlesRecipe(std::string_view recipe) const {
    return queue_.handlesRecipe(recipe);
}

core::Status Legacy32AudioRuntime::invokeRecipe(std::string_view recipe, Arm32State& state) {
    return queue_.invoke(recipe, state);
}

bool Legacy32AudioRuntime::handlesSymbol(std::string_view symbol) const {
    return symbol == "AudioComponentFindNext" || symbol == "AudioComponentInstanceNew" ||
           symbol == "AudioComponentInstanceDispose" || symbol == "AudioUnitSetProperty" ||
           symbol == "AudioUnitGetPropertyInfo" || symbol == "AudioUnitGetProperty" ||
           symbol == "AudioUnitInitialize" || symbol == "AudioUnitUninitialize" ||
           symbol == "AudioOutputUnitStart" || symbol == "AudioOutputUnitStop" ||
           symbol == "AudioUnitRender";
}

core::Status Legacy32AudioRuntime::invokeSymbol(std::string_view symbol, Arm32State& state) {
    if (symbol == "AudioComponentFindNext") return findComponent(state);
    if (symbol == "AudioComponentInstanceNew") return newInstance(state);
    if (symbol == "AudioComponentInstanceDispose") return disposeInstance(state);
    if (symbol == "AudioUnitSetProperty") return setProperty(state);
    if (symbol == "AudioUnitGetPropertyInfo") return getPropertyInfo(state);
    if (symbol == "AudioUnitGetProperty") return getProperty(state);
    if (symbol == "AudioUnitInitialize") return setInitialized(state, true);
    if (symbol == "AudioUnitUninitialize") return setInitialized(state, false);
    if (symbol == "AudioOutputUnitStart") return setStarted(state, true);
    if (symbol == "AudioOutputUnitStop") return setStarted(state, false);
    if (symbol == "AudioUnitRender") return render(state);
    return core::Status::error(core::StatusCode::Unsupported,
                               "unsupported Legacy32 AudioComponent/AudioUnit symbol");
}

core::Status Legacy32AudioRuntime::readStackU32(const Arm32State& state, uint32_t offset,
                                                uint32_t& value) const {
    std::array<uint8_t, 4> bytes{};
    auto status = memory_.read(state.sp + offset, bytes);
    if (status) value = decodeU32(bytes);
    return status;
}

core::Status Legacy32AudioRuntime::readDescription(
    uint32_t address, ComponentDescription& description) const {
    if (address == 0U) return invalid("Legacy32 AudioComponent description is null");
    std::array<uint8_t, 20> bytes{};
    auto status = memory_.read(address, bytes);
    if (!status) return status;
    description.type = decodeU32(std::span<const uint8_t>(bytes).subspan(0U, 4U));
    description.subtype = decodeU32(std::span<const uint8_t>(bytes).subspan(4U, 4U));
    description.manufacturer = decodeU32(std::span<const uint8_t>(bytes).subspan(8U, 4U));
    description.flags = decodeU32(std::span<const uint8_t>(bytes).subspan(12U, 4U));
    description.flagsMask = decodeU32(std::span<const uint8_t>(bytes).subspan(16U, 4U));
    return core::Status::ok();
}

core::Status Legacy32AudioRuntime::findComponent(Arm32State& state) {
    const uint32_t previous = state.r[0];
    ComponentDescription description;
    auto status = readDescription(state.r[1], description);
    if (!status) return status;

    if (previous != 0U) {
        state.r[0] = 0U;
        return core::Status::ok();
    }
    for (const auto& [handle, component] : components_) {
        if (component.description == description) {
            state.r[0] = handle;
            return core::Status::ok();
        }
    }
    if (nextComponentHandle_ < kComponentFloor)
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "Legacy32 AudioComponent handle range exhausted");
    const uint32_t handle = nextComponentHandle_;
    nextComponentHandle_ -= 4U;
    components_.emplace(handle, Component{handle, description});
    state.r[0] = handle;
    return core::Status::ok();
}

core::Status Legacy32AudioRuntime::newInstance(Arm32State& state) {
    const uint32_t component = state.r[0];
    const uint32_t output = state.r[1];
    if (!components_.contains(component) || output == 0U) {
        setOSStatus(state, kParamError);
        return core::Status::ok();
    }
    if (nextUnitHandle_ < kUnitFloor)
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "Legacy32 AudioUnit handle range exhausted");
    const uint32_t handle = nextUnitHandle_;
    nextUnitHandle_ -= 4U;
    auto status = writeU32(memory_, output, handle);
    if (!status) return status;
    units_.emplace(handle, Unit{handle, component, false, false, {}});
    setOSStatus(state, 0);
    return core::Status::ok();
}

core::Status Legacy32AudioRuntime::disposeInstance(Arm32State& state) {
    if (units_.erase(state.r[0]) == 0U) setOSStatus(state, kParamError);
    else setOSStatus(state, 0);
    return core::Status::ok();
}

core::Status Legacy32AudioRuntime::setProperty(Arm32State& state) {
    auto unit = units_.find(state.r[0]);
    if (unit == units_.end()) {
        setOSStatus(state, kParamError);
        return core::Status::ok();
    }
    uint32_t dataAddress = 0U, dataSize = 0U;
    auto status = readStackU32(state, 0U, dataAddress);
    if (!status) return status;
    status = readStackU32(state, 4U, dataSize);
    if (!status) return status;
    if (dataSize != 0U && dataAddress == 0U) {
        setOSStatus(state, kParamError);
        return core::Status::ok();
    }
    std::vector<uint8_t> data(dataSize);
    if (dataSize != 0U) {
        status = memory_.read(dataAddress, data);
        if (!status) return status;
    }
    unit->second.properties[PropertyKey{state.r[1], state.r[2], state.r[3]}] = std::move(data);
    setOSStatus(state, 0);
    return core::Status::ok();
}

core::Status Legacy32AudioRuntime::getPropertyInfo(Arm32State& state) {
    auto unit = units_.find(state.r[0]);
    if (unit == units_.end()) {
        setOSStatus(state, kParamError);
        return core::Status::ok();
    }
    uint32_t sizeAddress = 0U, writableAddress = 0U;
    auto status = readStackU32(state, 0U, sizeAddress);
    if (!status) return status;
    status = readStackU32(state, 4U, writableAddress);
    if (!status) return status;
    const auto property = unit->second.properties.find(
        PropertyKey{state.r[1], state.r[2], state.r[3]});
    if (property == unit->second.properties.end() || sizeAddress == 0U) {
        setOSStatus(state, kParamError);
        return core::Status::ok();
    }
    if (property->second.size() > std::numeric_limits<uint32_t>::max())
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "Legacy32 AudioUnit property is too large");
    status = writeU32(memory_, sizeAddress, static_cast<uint32_t>(property->second.size()));
    if (!status) return status;
    if (writableAddress != 0U) {
        status = writeByte(memory_, writableAddress, 1U);
        if (!status) return status;
    }
    setOSStatus(state, 0);
    return core::Status::ok();
}

core::Status Legacy32AudioRuntime::getProperty(Arm32State& state) {
    auto unit = units_.find(state.r[0]);
    if (unit == units_.end()) {
        setOSStatus(state, kParamError);
        return core::Status::ok();
    }
    uint32_t dataAddress = 0U, sizeAddress = 0U;
    auto status = readStackU32(state, 0U, dataAddress);
    if (!status) return status;
    status = readStackU32(state, 4U, sizeAddress);
    if (!status) return status;
    if (dataAddress == 0U || sizeAddress == 0U) {
        setOSStatus(state, kParamError);
        return core::Status::ok();
    }
    const auto property = unit->second.properties.find(
        PropertyKey{state.r[1], state.r[2], state.r[3]});
    if (property == unit->second.properties.end()) {
        setOSStatus(state, kParamError);
        return core::Status::ok();
    }
    std::array<uint8_t, 4> sizeBytes{};
    status = memory_.read(sizeAddress, sizeBytes);
    if (!status) return status;
    const uint32_t capacity = decodeU32(sizeBytes);
    if (capacity < property->second.size()) {
        setOSStatus(state, kParamError);
        return core::Status::ok();
    }
    if (!property->second.empty()) {
        status = memory_.write(dataAddress, property->second);
        if (!status) return status;
    }
    status = writeU32(memory_, sizeAddress, static_cast<uint32_t>(property->second.size()));
    if (!status) return status;
    setOSStatus(state, 0);
    return core::Status::ok();
}

core::Status Legacy32AudioRuntime::setInitialized(Arm32State& state, bool initialized) {
    auto unit = units_.find(state.r[0]);
    if (unit == units_.end()) setOSStatus(state, kParamError);
    else {
        unit->second.initialized = initialized;
        if (!initialized) unit->second.started = false;
        setOSStatus(state, 0);
    }
    return core::Status::ok();
}
core::Status Legacy32AudioRuntime::setStarted(Arm32State& state, bool started) {
    auto unit = units_.find(state.r[0]);
    if (unit == units_.end()) {
        setOSStatus(state, kParamError);
        return core::Status::ok();
    }
    if (started && !unit->second.initialized) {
        setOSStatus(state, kParamError);
        return core::Status::ok();
    }
    unit->second.started = started;
    setOSStatus(state, 0);
    return core::Status::ok();
}

core::Status Legacy32AudioRuntime::render(Arm32State& state) {
    const auto unit = units_.find(state.r[0]);
    if (unit == units_.end() || !unit->second.initialized) {
        setOSStatus(state, kParamError);
        return core::Status::ok();
    }
    uint32_t frames = 0U, bufferList = 0U;
    auto status = readStackU32(state, 0U, frames);
    if (!status) return status;
    status = readStackU32(state, 4U, bufferList);
    if (!status) return status;
    (void)frames;
    if (bufferList != 0U) {
        std::array<uint8_t, 4> countBytes{};
        status = memory_.read(bufferList, countBytes);
        if (!status) return status;
        const uint32_t count = decodeU32(countBytes);
        if (count > 32U) return invalid("Legacy32 AudioBufferList has too many buffers");
        for (uint32_t index = 0; index < count; ++index) {
            const uint64_t entry64 = static_cast<uint64_t>(bufferList) + 4ULL +
                                     static_cast<uint64_t>(index) * 12ULL;
            if (entry64 > std::numeric_limits<uint32_t>::max() - 12ULL)
                return invalid("Legacy32 AudioBufferList address overflows guest space");
            const uint32_t entry = static_cast<uint32_t>(entry64);
            std::array<uint8_t, 8> metadata{};
            status = memory_.read(entry + 4U, metadata);
            if (!status) return status;
            const uint32_t byteSize = decodeU32(std::span<const uint8_t>(metadata).subspan(0U, 4U));
            const uint32_t data = decodeU32(std::span<const uint8_t>(metadata).subspan(4U, 4U));
            if (byteSize == 0U || data == 0U) continue;
            status = memory_.validate(data, byteSize, MemoryAccess::Write);
            if (!status) return status;
            std::memset(memory_.base() + data, 0, byteSize);
        }
    }
    setOSStatus(state, 0);
    return core::Status::ok();
}

}  // namespace mosaic::legacy32
