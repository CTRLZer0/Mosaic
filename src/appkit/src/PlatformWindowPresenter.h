#pragma once

#include <cstddef>

namespace mosaic::appkit::detail {

struct WindowRect {
    double x = 0;
    double y = 0;
    double width = 0;
    double height = 0;
};

enum class PlatformWindowBackend {
    Headless,
    UIKit,
};

class PlatformWindowPresenter {
public:
    virtual ~PlatformWindowPresenter() = default;

    virtual void* createWindow(const WindowRect& contentRect) = 0;
    virtual void setTitle(void* window, void* title) = 0;
    virtual void present(void* window) = 0;
    virtual void setHostScene(void* scene) = 0;
    virtual PlatformWindowBackend backend() const = 0;
    virtual size_t presentedWindowCount() const = 0;
};

PlatformWindowPresenter& platformWindowPresenter();

}  // namespace mosaic::appkit::detail
