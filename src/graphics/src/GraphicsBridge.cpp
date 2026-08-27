#include <mosaic/graphics/GraphicsBridge.h>

namespace mosaic::graphics {

void* GraphicsBridge::forwardMetalDevice() {
    return nullptr;
}

void GraphicsBridge::setPreferredBackend(Backend backend) {
    backend_ = backend;
}

bool GraphicsBridge::supportsBackend(Backend backend) {
    switch (backend) {
        case Backend::NativeMetal:
            return true;
        case Backend::Angle:
        case Backend::MoltenVK:
            return false;
    }
    return false;
}

}  // namespace mosaic::graphics
