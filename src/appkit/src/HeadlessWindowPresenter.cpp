#include "PlatformWindowPresenter.h"

#include <TargetConditionals.h>

#if !TARGET_OS_IOS

namespace mosaic::appkit::detail {

namespace {

class HeadlessWindowPresenter final : public PlatformWindowPresenter {
public:
    void* createWindow(const WindowRect& contentRect) override {
        (void)contentRect;
        return nullptr;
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

private:
    size_t presentedWindowCount_ = 0;
};

}  // namespace

PlatformWindowPresenter& platformWindowPresenter() {
    static HeadlessWindowPresenter presenter;
    return presenter;
}

}  // namespace mosaic::appkit::detail

#endif
