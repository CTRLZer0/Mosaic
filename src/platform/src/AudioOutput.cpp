#include <mosaic/platform/AudioOutput.h>

#include <algorithm>
#include <cstring>
#include <mutex>
#include <utility>

#if defined(__APPLE__)
#include <AudioToolbox/AudioQueue.h>
#endif

namespace mosaic::platform {
namespace {

core::Status audioError(const char* message) {
    return core::Status::error(core::StatusCode::InternalError, message);
}

class NullAudioOutputSink final : public AudioOutputSink {
public:
    core::Status open(const AudioOutputFormat& format) override {
        if (!(format.sampleRate > 0.0) || format.channels == 0 || format.bytesPerFrame == 0)
            return core::Status::error(core::StatusCode::InvalidArgument,
                                       "audio output format is incomplete");
        opened_ = true;
        return core::Status::ok();
    }
    core::Status submit(std::span<const uint8_t>) override {
        return opened_ ? core::Status::ok()
                       : audioError("audio output sink is not open");
    }
    core::Status start() override {
        return opened_ ? core::Status::ok()
                       : audioError("audio output sink is not open");
    }
    void stop() noexcept override { opened_ = false; }
private:
    bool opened_ = false;
};

#if defined(__APPLE__)
class AppleAudioQueueSink final : public AudioOutputSink {
public:
    ~AppleAudioQueueSink() override { stop(); }

    core::Status open(const AudioOutputFormat& format) override {
        stop();
        if (!(format.sampleRate > 0.0) || format.channels == 0 ||
            format.bytesPerFrame == 0 || format.bitsPerChannel == 0 ||
            !format.interleaved) {
            return core::Status::error(core::StatusCode::InvalidArgument,
                                       "unsupported host PCM output format");
        }
        AudioStreamBasicDescription asbd{};
        asbd.mSampleRate = format.sampleRate;
        asbd.mFormatID = kAudioFormatLinearPCM;
        asbd.mFormatFlags = kAudioFormatFlagIsPacked;
        if (format.floatingPoint) asbd.mFormatFlags |= kAudioFormatFlagIsFloat;
        if (format.signedInteger) asbd.mFormatFlags |= kAudioFormatFlagIsSignedInteger;
        if (format.bigEndian) asbd.mFormatFlags |= kAudioFormatFlagIsBigEndian;
        asbd.mBytesPerPacket = format.bytesPerPacket != 0
            ? format.bytesPerPacket : format.bytesPerFrame * format.framesPerPacket;
        asbd.mFramesPerPacket = format.framesPerPacket;
        asbd.mBytesPerFrame = format.bytesPerFrame;
        asbd.mChannelsPerFrame = format.channels;
        asbd.mBitsPerChannel = format.bitsPerChannel;
        const OSStatus result = AudioQueueNewOutput(&asbd, &AppleAudioQueueSink::bufferComplete,
                                                    this, nullptr, nullptr, 0, &queue_);
        if (result != noErr || queue_ == nullptr) {
            queue_ = nullptr;
            return audioError("unable to create host AudioQueue output");
        }
        return core::Status::ok();
    }

    core::Status submit(std::span<const uint8_t> bytes) override {
        std::scoped_lock lock(mutex_);
        if (queue_ == nullptr) return audioError("audio output sink is not open");
        if (bytes.empty()) return core::Status::ok();
        if (bytes.size() > UINT32_MAX)
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       "audio output buffer exceeds host AudioQueue limit");
        AudioQueueBufferRef buffer = nullptr;
        OSStatus result = AudioQueueAllocateBuffer(queue_, static_cast<UInt32>(bytes.size()), &buffer);
        if (result != noErr || buffer == nullptr)
            return audioError("unable to allocate host AudioQueue buffer");
        std::memcpy(buffer->mAudioData, bytes.data(), bytes.size());
        buffer->mAudioDataByteSize = static_cast<UInt32>(bytes.size());
        result = AudioQueueEnqueueBuffer(queue_, buffer, 0, nullptr);
        if (result != noErr) {
            AudioQueueFreeBuffer(queue_, buffer);
            return audioError("unable to enqueue host AudioQueue buffer");
        }
        return core::Status::ok();
    }

    core::Status start() override {
        std::scoped_lock lock(mutex_);
        if (queue_ == nullptr) return audioError("audio output sink is not open");
        if (started_) return core::Status::ok();
        const OSStatus result = AudioQueueStart(queue_, nullptr);
        if (result != noErr) return audioError("unable to start host AudioQueue output");
        started_ = true;
        return core::Status::ok();
    }

    void stop() noexcept override {
        std::scoped_lock lock(mutex_);
        if (queue_ != nullptr) {
            AudioQueueStop(queue_, true);
            AudioQueueDispose(queue_, true);
            queue_ = nullptr;
        }
        started_ = false;
    }

private:
    static void bufferComplete(void* userData, AudioQueueRef queue, AudioQueueBufferRef buffer) {
        if (userData == nullptr || queue == nullptr || buffer == nullptr) return;
        AudioQueueFreeBuffer(queue, buffer);
    }

    std::mutex mutex_;
    AudioQueueRef queue_ = nullptr;
    bool started_ = false;
};
#endif

}  // namespace

std::unique_ptr<AudioOutputSink> createAudioOutputSink() {
#if defined(__APPLE__)
    return std::make_unique<AppleAudioQueueSink>();
#else
    return std::make_unique<NullAudioOutputSink>();
#endif
}

}  // namespace mosaic::platform
