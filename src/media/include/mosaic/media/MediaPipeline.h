#pragma once

#include <string>

#include <mosaic/core/Status.h>

namespace mosaic::media {

enum class MediaType {
    Audio,
    Video,
};

struct PlaybackRequest {
    std::string url;
    MediaType type = MediaType::Video;
};

class MediaPipeline {
public:
    core::Status prepare(const PlaybackRequest& request);
    void stop();
    bool playing() const { return playing_; }

private:
    bool playing_ = false;
};

}  // namespace mosaic::media
