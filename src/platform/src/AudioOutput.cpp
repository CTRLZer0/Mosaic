#include <mosaic/platform/AudioOutput.h>

#include <algorithm>
#include <cstring>
#include <deque>
#include <mutex>
#include <unordered_map>
#include <utility>

#if defined(__APPLE__)
#include <AudioToolbox/AudioQueue.h>
#endif

namespace mosaic::platform {
namespace {

core::Status audioError(const char* message) {
    return core::Status::error(core::StatusCode::InternalError, message);
}

// NOTE: Non-Apple hosts currently fall back to this synthetic completion sink.
// It performs no playback; Linux/Windows host support must replace it with a
// real backend (or explicit unsupported failure) before claiming audio output.
// See docs/LINUX_HOST_BOUNDARY_AUDIT.md.
class NullAudioOutputSink final : public AudioOutputSink {
public:
    core::Status open(const AudioOutputFormat& format) override {
        if (!(format.sampleRate > 0.0) || format.channels == 0 || format.bytesPerFrame == 0)
            return core::Status::error(core::StatusCode::InvalidArgument,
                                       "audio output format is incomplete");
        opened_ = true;
        return core::Status::ok();
    }
    core::Status submit(std::span<const uint8_t>, uint64_t token) override {
        if (!opened_) return audioError("audio output sink is not open");
        if (started_) completed_.push_back(token);
        else pending_.push_back(token);
        return core::Status::ok();
    }
    core::Status start() override {
        if (!opened_) return audioError("audio output sink is not open");
        started_ = true;
        completed_.insert(completed_.end(), pending_.begin(), pending_.end());
        pending_.clear();
        return core::Status::ok();
    }
    bool pollCompleted(uint64_t& token) override {
        if (completed_.empty()) return false;
        token = completed_.front();
        completed_.pop_front();
        return true;
    }
    void stop() noexcept override {
        opened_ = false;
        started_ = false;
        pending_.clear();
        completed_.clear();
    }
private:
    bool opened_ = false;
    bool started_ = false;
    std::deque<uint64_t> pending_;
    std::deque<uint64_t> completed_;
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

    core::Status submit(std::span<const uint8_t> bytes, uint64_t token) override {
        std::scoped_lock lock(mutex_);
        if (queue_ == nullptr) return audioError("audio output sink is not open");
        if (bytes.empty()) {
            completed_.push_back(token);
            return core::Status::ok();
        }
        if (bytes.size() > UINT32_MAX)
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       "audio output buffer exceeds host AudioQueue limit");
        AudioQueueBufferRef buffer = nullptr;
        OSStatus result = AudioQueueAllocateBuffer(queue_, static_cast<UInt32>(bytes.size()), &buffer);
        if (result != noErr || buffer == nullptr)
            return audioError("unable to allocate host AudioQueue buffer");
        std::memcpy(buffer->mAudioData, bytes.data(), bytes.size());
        buffer->mAudioDataByteSize = static_cast<UInt32>(bytes.size());
        pending_.emplace(buffer, token);
        result = AudioQueueEnqueueBuffer(queue_, buffer, 0, nullptr);
        if (result != noErr) {
            pending_.erase(buffer);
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

    bool pollCompleted(uint64_t& token) override {
        std::scoped_lock lock(mutex_);
        if (completed_.empty()) return false;
        token = completed_.front();
        completed_.pop_front();
        return true;
    }

    void stop() noexcept override {
        AudioQueueRef queue = nullptr;
        {
            std::scoped_lock lock(mutex_);
            queue = std::exchange(queue_, nullptr);
            started_ = false;
        }
        // Never hold mutex_ while synchronously stopping/disposal: AudioQueue
        // may run completion callbacks during this operation.
        if (queue != nullptr) {
            AudioQueueStop(queue, true);
            AudioQueueDispose(queue, true);
        }
        std::scoped_lock lock(mutex_);
        pending_.clear();
        completed_.clear();
    }

private:
    static void bufferComplete(void* userData, AudioQueueRef queue, AudioQueueBufferRef buffer) {
        if (userData == nullptr || queue == nullptr || buffer == nullptr) return;
        auto& self = *static_cast<AppleAudioQueueSink*>(userData);
        {
            std::scoped_lock lock(self.mutex_);
            if (const auto found = self.pending_.find(buffer); found != self.pending_.end()) {
                self.completed_.push_back(found->second);
                self.pending_.erase(found);
            }
        }
        AudioQueueFreeBuffer(queue, buffer);
    }

    std::mutex mutex_;
    AudioQueueRef queue_ = nullptr;
    bool started_ = false;
    std::unordered_map<AudioQueueBufferRef, uint64_t> pending_;
    std::deque<uint64_t> completed_;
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
