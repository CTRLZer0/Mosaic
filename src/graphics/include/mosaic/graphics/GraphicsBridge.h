#pragma once

#include <string_view>

namespace mosaic::graphics {

enum class Backend {
    NativeMetal,
    Angle,
    MoltenVK,
};

class GraphicsBridge {
public:
    void* forwardMetalDevice();
    void setPreferredBackend(Backend backend);
    static bool supportsBackend(Backend backend);

private:
    Backend backend_ = Backend::NativeMetal;
};

}  // namespace mosaic::graphics
