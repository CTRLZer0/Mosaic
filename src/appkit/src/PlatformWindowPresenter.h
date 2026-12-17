#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace mosaic::graphics {
struct SceneShape;
}

namespace mosaic::appkit::detail {

struct WindowRect {
    double x = 0;
    double y = 0;
    double width = 0;
    double height = 0;
};

enum class PlatformSubviewPlacement { Front, Back, Above, Below, AtIndex };

enum class PlatformWindowBackend {
    Headless,
    UIKit,
    Cocoa,
    Win32,
};

class PlatformWindowPresenter {
public:
    virtual ~PlatformWindowPresenter() = default;

    virtual void* createWindow(const WindowRect& contentRect) = 0;
    virtual void* windowContentView(void* window) = 0;
    virtual void* createView(const WindowRect& frame) = 0;
    virtual void* createLabel(void* text) = 0;
    virtual void* createButton(void* title, void* guestButton) = 0;
    virtual void bindSemanticHandle(void*, uint64_t) {}
    virtual void setViewFrame(void* view, const WindowRect& frame) = 0;
    virtual void setWindowFrame(void* window, const WindowRect& frame) {
        setViewFrame(window, frame);
    }
    virtual void addSubview(void* parent, void* child) = 0;
    virtual void placeSubview(void* parent, void* child, void* relativeTo, size_t index,
                              PlatformSubviewPlacement placement) {
        (void)relativeTo;
        (void)index;
        (void)placement;
        addSubview(parent, child);
    }
    virtual void removeFromSuperview(void*) {}
    virtual void setLabelText(void* label, void* text) = 0;
    virtual void setLabelTextUTF8(void*, std::string_view) {}
    virtual void setLabelAlignment(void* label, uint64_t alignment) = 0;
    virtual void setLabelTextRGBA(void*, double, double, double, double) {}
    virtual void setLabelFontSize(void*, double) {}
    virtual void setViewCornerRadius(void*, double) {}
    virtual void setViewBorderRGBA(void*, double, double, double, double, double) {}
    virtual void setViewClipsToBounds(void*, bool) {}
    virtual void setViewImageData(void*, const void*, size_t) {}
    virtual void setViewBitmap(void*, const void*, size_t, uint32_t, uint32_t, uint32_t, uint32_t) {}
    virtual void setViewAlpha(void*, double) {}
    virtual void setViewBackgroundRGBA(void*, double, double, double, double) {}
    // Recorded vector content (AppKit/CoreGraphics scene bridge).
    virtual void appendShape(void*, const graphics::SceneShape&) {}
    virtual void clearShapes(void*) {}
    virtual void setTitle(void* window, void* title) = 0;
    virtual void setTitleUTF8(void*, std::string_view) {}
    virtual void present(void* window) = 0;
    virtual void hide(void*) {}
    virtual void minimize(void*) {}
    virtual void restore(void*) {}
    virtual void setZoomed(void*, bool) {}
    virtual void setFullScreen(void*, bool) {}
    virtual void pumpEvents() {}
    virtual void runEventLoop() {}
    virtual void setHostScene(void* scene) = 0;
    virtual PlatformWindowBackend backend() const = 0;
    virtual size_t presentedWindowCount() const = 0;
    virtual size_t attachedViewCount() const = 0;
};

PlatformWindowPresenter& platformWindowPresenter();

}  // namespace mosaic::appkit::detail
