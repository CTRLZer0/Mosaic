#pragma once

#include <cstdint>
#include <memory>
#include <span>

#include <mosaic/core/Status.h>

namespace mosaic::platform {

struct AudioOutputFormat {
    double sampleRate = 0.0;
    uint32_t channels = 0;
    uint32_t bytesPerFrame = 0;
    uint32_t framesPerPacket = 1;
    uint32_t bytesPerPacket = 0;
    uint32_t bitsPerChannel = 0;
    bool floatingPoint = false;
    bool signedInteger = false;
    bool bigEndian = false;
    bool interleaved = true;
};

class AudioOutputSink {
public:
    virtual ~AudioOutputSink() = default;
    virtual core::Status open(const AudioOutputFormat& format) = 0;
    // Submission tokens are opaque to the host backend and are returned only
    // after the corresponding PCM buffer has completed playback. This lets
    // guest runtimes schedule callbacks cooperatively on their own executor.
    virtual core::Status submit(std::span<const uint8_t> bytes, uint64_t token) = 0;
    virtual core::Status start() = 0;
    virtual bool pollCompleted(uint64_t& token) = 0;
    virtual void stop() noexcept = 0;
};

// Creates the best host PCM sink available for the current platform. Backends
// translate only normalized PCM; guest framework/ABI semantics stay above this layer.
std::unique_ptr<AudioOutputSink> createAudioOutputSink();

}  // namespace mosaic::platform
