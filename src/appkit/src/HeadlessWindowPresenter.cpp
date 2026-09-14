#include "PlatformWindowPresenter.h"

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

#if !defined(_WIN32) && (!defined(__APPLE__) || (!TARGET_OS_IOS && !TARGET_OS_OSX))

namespace mosaic::appkit::detail {

namespace {

class HeadlessWindowPresenter final : public PlatformWindowPresenter {
public:
    void* createWindow(const WindowRect& contentRect) override {
        (void)contentRect;
        return nullptr;
    }

    void* windowContentView(void* window) override {
        (void)window;
        return nullptr;
    }

    void* createView(const WindowRect& frame) override {
        (void)frame;
        return nullptr;
    }

    void* createLabel(void* text) override {
        (void)text;
        return nullptr;
    }

    void* createButton(void* title, void* guestButton) override {
        (void)title;
        (void)guestButton;
        return nullptr;
    }

    void setViewFrame(void* view, const WindowRect& frame) override {
        (void)view;
        (void)frame;
    }

    void addSubview(void* parent, void* child) override {
        (void)parent;
        (void)child;
        ++attachedViewCount_;
    }

    void setLabelText(void* label, void* text) override {
        (void)label;
        (void)text;
    }

    void setLabelAlignment(void* label, uint64_t alignment) override {
        (void)label;
        (void)alignment;
    }

    void setTitle(void* window, void* title) override {
        (void)window;
        (void)title;
    }

    void present(void* window) override {
        (void)window;
        ++presentedWindowCount_;
    }

    void setHostScene(void* scene) override {
        (void)scene;
    }

    PlatformWindowBackend backend() const override {
        return PlatformWindowBackend::Headless;
    }

    size_t presentedWindowCount() const override {
        return presentedWindowCount_;
    }

    size_t attachedViewCount() const override {
        return attachedViewCount_;
    }

private:
    size_t presentedWindowCount_ = 0;
    size_t attachedViewCount_ = 0;
};

}  // namespace

PlatformWindowPresenter& platformWindowPresenter() {
    static HeadlessWindowPresenter presenter;
    return presenter;
}

}  // namespace mosaic::appkit::detail

#endif
