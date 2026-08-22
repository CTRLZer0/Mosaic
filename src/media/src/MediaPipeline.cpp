#include <mosaic/media/MediaPipeline.h>

namespace mosaic::media {

core::Status MediaPipeline::prepare(const PlaybackRequest& request) {
    return core::Status::error(core::StatusCode::Unsupported,
                               "media pipeline not implemented yet: " + request.url);
}

void MediaPipeline::stop() {
    playing_ = false;
}

}  // namespace mosaic::media
