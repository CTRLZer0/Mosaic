// Mosaic — single backend-neutral UIKit presentation authority.
// SPDX-License-Identifier: AGPL-3.0-only
#include <mosaic/appkit/UIKitPresenter.h>

#include "PlatformWindowPresenter.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace mosaic::appkit::detail {
namespace {

bool presenterTraceEnabled() {
    const char* value = std::getenv("MOSAIC_UIKIT_TRACE");
    return value != nullptr && value[0] != '\0' && value[0] != '0';
}

struct UIKitObjectState {
    MosaicUIKitObjectKind kind = MOSAIC_UIKIT_OBJECT_INVALID;
    WindowRect frame{};
    void* hostObject = nullptr;
    MosaicUIKitHandle superview = 0;
    bool visible = false;
};

class UIKitPresenter final {
public:
    static UIKitPresenter& shared() {
        static UIKitPresenter presenter;
        return presenter;
    }

    void reset() {
        std::scoped_lock lock(mutex_);
        objects_.clear();
        nextHandle_ = 1;
        presentedWindowCount_ = 0;
    }

    MosaicUIKitHandle createWindow(const MosaicUIKitRect& rect) {
        std::scoped_lock lock(mutex_);
        void* host = platformWindowPresenter().createWindow(toPlatformRect(rect));
        const MosaicUIKitHandle handle = insert(MOSAIC_UIKIT_OBJECT_WINDOW, rect, host);
        if (presenterTraceEnabled())
            std::fprintf(stderr, "[uikit-presenter] create-window handle=%llu host=%p %.0fx%.0f\n",
                         static_cast<unsigned long long>(handle), host, rect.width, rect.height);
        return handle;
    }

    MosaicUIKitHandle createView(const MosaicUIKitRect& rect) {
        std::scoped_lock lock(mutex_);
        void* host = platformWindowPresenter().createView(toPlatformRect(rect));
        const MosaicUIKitHandle handle = insert(MOSAIC_UIKIT_OBJECT_VIEW, rect, host);
        platformWindowPresenter().bindSemanticHandle(host, handle);
        if (presenterTraceEnabled())
            std::fprintf(stderr, "[uikit-presenter] create-view handle=%llu host=%p frame=%.0f,%.0f %.0fx%.0f\n",
                         static_cast<unsigned long long>(handle), host, rect.x, rect.y,
                         rect.width, rect.height);
        return handle;
    }

    MosaicUIKitHandle createLabel(const MosaicUIKitRect& rect, const char* text) {
        std::scoped_lock lock(mutex_);
        void* host = platformWindowPresenter().createLabel(nullptr);
        const MosaicUIKitHandle handle = insert(MOSAIC_UIKIT_OBJECT_LABEL, rect, host);
        platformWindowPresenter().bindSemanticHandle(host, handle);
        platformWindowPresenter().setViewFrame(host, toPlatformRect(rect));
        platformWindowPresenter().setLabelTextUTF8(host, safeText(text));
        return handle;
    }

    MosaicUIKitHandle windowContentView(MosaicUIKitHandle window) {
        std::scoped_lock lock(mutex_);
        auto* state = find(window);
        if (state == nullptr || state->kind != MOSAIC_UIKIT_OBJECT_WINDOW) return 0;
        if (state->contentView != 0) return state->contentView;
        void* host = platformWindowPresenter().windowContentView(state->hostObject);
        const MosaicUIKitHandle content =
            insert(MOSAIC_UIKIT_OBJECT_VIEW, fromPlatformRect(state->frame), host);
        find(window)->contentView = content;
        return content;
    }

    void setFrame(MosaicUIKitHandle object, const MosaicUIKitRect& rect) {
        std::scoped_lock lock(mutex_);
        auto* state = find(object);
        if (state == nullptr) return;
        state->frame = toPlatformRect(rect);
        if (state->kind == MOSAIC_UIKIT_OBJECT_WINDOW) {
            platformWindowPresenter().setWindowFrame(state->hostObject, state->frame);
        } else {
            platformWindowPresenter().setViewFrame(state->hostObject, state->frame);
        }
    }

    MosaicUIKitRect frame(MosaicUIKitHandle object) {
        std::scoped_lock lock(mutex_);
        const auto* state = find(object);
        return state != nullptr ? fromPlatformRect(state->frame) : MosaicUIKitRect{};
    }

    void addSubview(MosaicUIKitHandle parent, MosaicUIKitHandle child) {
        placeSubview(parent, child, 0, 0, MOSAIC_UIKIT_SUBVIEW_FRONT);
    }

    void placeSubview(MosaicUIKitHandle parent, MosaicUIKitHandle child,
                      MosaicUIKitHandle relativeTo, size_t requestedIndex,
                      MosaicUIKitSubviewPlacement placement) {
        std::scoped_lock lock(mutex_);
        auto* parentState = find(parent);
        auto* childState = find(child);
        if (parentState == nullptr || childState == nullptr || parent == child) return;

        // UIKit view hierarchies are trees. Reject cycles before mutating either
        // semantic state or the host backend.
        for (MosaicUIKitHandle ancestor = parent; ancestor != 0;) {
            if (ancestor == child) return;
            const auto* state = find(ancestor);
            if (state == nullptr) break;
            ancestor = state->superview;
        }

        if (childState->superview != 0) {
            if (auto* oldParent = find(childState->superview); oldParent != nullptr) {
                std::erase(oldParent->children, child);
            }
        }
        std::erase(parentState->children, child);

        size_t insertionIndex = parentState->children.size();
        if (placement == MOSAIC_UIKIT_SUBVIEW_BACK) {
            insertionIndex = 0;
        } else if (placement == MOSAIC_UIKIT_SUBVIEW_AT_INDEX) {
            insertionIndex = std::min(requestedIndex, parentState->children.size());
        } else if (placement == MOSAIC_UIKIT_SUBVIEW_ABOVE ||
                   placement == MOSAIC_UIKIT_SUBVIEW_BELOW) {
            const auto relative = std::find(parentState->children.begin(),
                                            parentState->children.end(), relativeTo);
            if (relative != parentState->children.end()) {
                insertionIndex = static_cast<size_t>(relative - parentState->children.begin());
                if (placement == MOSAIC_UIKIT_SUBVIEW_ABOVE) ++insertionIndex;
            }
        }
        parentState->children.insert(parentState->children.begin() +
                                         static_cast<std::ptrdiff_t>(insertionIndex),
                                     child);
        childState->superview = parent;

        void* hostParent = parentState->hostObject;
        if (parentState->kind == MOSAIC_UIKIT_OBJECT_WINDOW) {
            hostParent = platformWindowPresenter().windowContentView(parentState->hostObject);
        }
        void* hostRelative = nullptr;
        if (const auto* relativeState = find(relativeTo); relativeState != nullptr &&
            relativeState->superview == parent) {
            hostRelative = relativeState->hostObject;
        }
        platformWindowPresenter().placeSubview(hostParent, childState->hostObject,
                                               hostRelative, insertionIndex,
                                               platformPlacement(placement));
        if (presenterTraceEnabled()) {
            std::fprintf(stderr,
                         "[uikit-presenter] place-subview parent=%llu child=%llu index=%zu placement=%u frame=%.0f,%.0f %.0fx%.0f\n",
                         static_cast<unsigned long long>(parent),
                         static_cast<unsigned long long>(child), insertionIndex,
                         static_cast<unsigned>(placement), childState->frame.x,
                         childState->frame.y, childState->frame.width, childState->frame.height);
        }
    }

    void removeFromSuperview(MosaicUIKitHandle child) {
        std::scoped_lock lock(mutex_);
        auto* childState = find(child);
        if (childState == nullptr || childState->superview == 0) return;
        if (auto* parentState = find(childState->superview); parentState != nullptr) {
            std::erase(parentState->children, child);
        }
        platformWindowPresenter().removeFromSuperview(childState->hostObject);
        childState->superview = 0;
    }

    size_t subviewCount(MosaicUIKitHandle parent) {
        std::scoped_lock lock(mutex_);
        const auto* state = find(parent);
        return state != nullptr ? state->children.size() : 0;
    }

    MosaicUIKitHandle subviewAtIndex(MosaicUIKitHandle parent, size_t index) {
        std::scoped_lock lock(mutex_);
        const auto* state = find(parent);
        if (state == nullptr || index >= state->children.size()) return 0;
        return state->children[index];
    }

    void setLabelText(MosaicUIKitHandle label, const char* text) {
        std::scoped_lock lock(mutex_);
        auto* state = find(label);
        if (state == nullptr || state->kind != MOSAIC_UIKIT_OBJECT_LABEL) return;
        platformWindowPresenter().setLabelTextUTF8(state->hostObject, safeText(text));
    }

    void setLabelAlignment(MosaicUIKitHandle label, uint64_t alignment) {
        std::scoped_lock lock(mutex_);
        auto* state = find(label);
        if (state == nullptr || state->kind != MOSAIC_UIKIT_OBJECT_LABEL) return;
        platformWindowPresenter().setLabelAlignment(state->hostObject, alignment);
    }

    void setLabelTextRGBA(MosaicUIKitHandle label, double red, double green, double blue,
                          double alpha) {
        std::scoped_lock lock(mutex_);
        auto* state = find(label);
        if (state == nullptr || state->kind != MOSAIC_UIKIT_OBJECT_LABEL) return;
        platformWindowPresenter().setLabelTextRGBA(state->hostObject, red, green, blue, alpha);
    }

    void setViewImageData(MosaicUIKitHandle object, const void* bytes, size_t length) {
        std::scoped_lock lock(mutex_);
        auto* state = find(object);
        if (state == nullptr || state->kind == MOSAIC_UIKIT_OBJECT_WINDOW) return;
        platformWindowPresenter().setViewImageData(state->hostObject, bytes, length);
    }

    void setViewBitmap(MosaicUIKitHandle object, const void* bytes, size_t length,
                       uint32_t width, uint32_t height, uint32_t bytesPerRow,
                       MosaicUIKitPixelFormat format) {
        std::scoped_lock lock(mutex_);
        auto* state = find(object);
        if (state == nullptr || state->kind == MOSAIC_UIKIT_OBJECT_WINDOW) return;
        platformWindowPresenter().setViewBitmap(state->hostObject, bytes, length, width, height,
                                                 bytesPerRow, static_cast<uint32_t>(format));
    }

    void setViewAlpha(MosaicUIKitHandle object, double alpha) {
        std::scoped_lock lock(mutex_);
        auto* state = find(object);
        if (state == nullptr) return;
        platformWindowPresenter().setViewAlpha(state->hostObject, alpha);
    }

    void setViewBackgroundRGBA(MosaicUIKitHandle object, double red, double green, double blue,
                               double alpha) {
        std::scoped_lock lock(mutex_);
        auto* state = find(object);
        if (state == nullptr) return;
        platformWindowPresenter().setViewBackgroundRGBA(state->hostObject, red, green, blue, alpha);
    }

    void setTitle(MosaicUIKitHandle window, const char* title) {
        std::scoped_lock lock(mutex_);
        auto* state = find(window);
        if (state == nullptr || state->kind != MOSAIC_UIKIT_OBJECT_WINDOW) return;
        platformWindowPresenter().setTitleUTF8(state->hostObject, safeText(title));
    }

    void present(MosaicUIKitHandle window) {
        std::scoped_lock lock(mutex_);
        auto* state = find(window);
        if (state == nullptr || state->kind != MOSAIC_UIKIT_OBJECT_WINDOW) {
            if (presenterTraceEnabled())
                std::fprintf(stderr, "[uikit-presenter] present-rejected handle=%llu\n",
                             static_cast<unsigned long long>(window));
            return;
        }
        platformWindowPresenter().present(state->hostObject);
        if (!state->visible) ++presentedWindowCount_;
        state->visible = true;
        if (presenterTraceEnabled())
            std::fprintf(stderr, "[uikit-presenter] present handle=%llu host=%p count=%zu\n",
                         static_cast<unsigned long long>(window), state->hostObject,
                         presentedWindowCount_);
    }

    void hide(MosaicUIKitHandle window) {
        std::scoped_lock lock(mutex_);
        auto* state = find(window);
        if (state == nullptr || state->kind != MOSAIC_UIKIT_OBJECT_WINDOW) return;
        platformWindowPresenter().hide(state->hostObject);
        state->visible = false;
    }

    MosaicUIKitObjectKind kind(MosaicUIKitHandle object) {
        std::scoped_lock lock(mutex_);
        const auto* state = find(object);
        return state != nullptr ? state->kind : MOSAIC_UIKIT_OBJECT_INVALID;
    }

    MosaicUIKitHandle superview(MosaicUIKitHandle object) {
        std::scoped_lock lock(mutex_);
        const auto* state = find(object);
        return state != nullptr ? state->superview : 0;
    }

    bool visible(MosaicUIKitHandle object) {
        std::scoped_lock lock(mutex_);
        const auto* state = find(object);
        return state != nullptr && state->visible;
    }

    size_t objectCount() {
        std::scoped_lock lock(mutex_);
        return objects_.size();
    }

    size_t presentedWindowCount() {
        std::scoped_lock lock(mutex_);
        return presentedWindowCount_;
    }

    void* hostObject(MosaicUIKitHandle object) {
        std::scoped_lock lock(mutex_);
        const auto* state = find(object);
        return state != nullptr ? state->hostObject : nullptr;
    }

    void setPointerEventCallback(MosaicUIKitPointerEventCallback callback, void* context) {
        std::scoped_lock lock(mutex_);
        pointerEventCallback_ = callback;
        pointerEventContext_ = context;
    }

    void dispatchPointerEvent(MosaicUIKitHandle object, MosaicUIKitPointerPhase phase,
                              double x, double y, double timestamp) {
        MosaicUIKitPointerEventCallback callback = nullptr;
        void* context = nullptr;
        {
            std::scoped_lock lock(mutex_);
            if (find(object) == nullptr) return;
            callback = pointerEventCallback_;
            context = pointerEventContext_;
        }
        if (callback != nullptr)
            callback(object, phase, x, y, timestamp, context);
    }

private:
    struct StoredState : UIKitObjectState {
        MosaicUIKitHandle contentView = 0;
        std::vector<MosaicUIKitHandle> children;
    };

    static PlatformSubviewPlacement platformPlacement(MosaicUIKitSubviewPlacement placement) {
        switch (placement) {
            case MOSAIC_UIKIT_SUBVIEW_BACK: return PlatformSubviewPlacement::Back;
            case MOSAIC_UIKIT_SUBVIEW_ABOVE: return PlatformSubviewPlacement::Above;
            case MOSAIC_UIKIT_SUBVIEW_BELOW: return PlatformSubviewPlacement::Below;
            case MOSAIC_UIKIT_SUBVIEW_AT_INDEX: return PlatformSubviewPlacement::AtIndex;
            case MOSAIC_UIKIT_SUBVIEW_FRONT: return PlatformSubviewPlacement::Front;
        }
        return PlatformSubviewPlacement::Front;
    }

    static WindowRect toPlatformRect(const MosaicUIKitRect& rect) {
        return {rect.x, rect.y, rect.width, rect.height};
    }

    static MosaicUIKitRect fromPlatformRect(const WindowRect& rect) {
        return {rect.x, rect.y, rect.width, rect.height};
    }

    static std::string_view safeText(const char* text) {
        return text != nullptr ? std::string_view(text) : std::string_view{};
    }

    MosaicUIKitHandle insert(MosaicUIKitObjectKind kind, const MosaicUIKitRect& rect, void* host) {
        MosaicUIKitHandle handle = nextHandle_++;
        if (handle == 0) handle = nextHandle_++;
        StoredState state;
        state.kind = kind;
        state.frame = toPlatformRect(rect);
        state.hostObject = host;
        objects_.emplace(handle, state);
        return handle;
    }

    StoredState* find(MosaicUIKitHandle handle) {
        auto it = objects_.find(handle);
        return it != objects_.end() ? &it->second : nullptr;
    }

    const StoredState* find(MosaicUIKitHandle handle) const {
        auto it = objects_.find(handle);
        return it != objects_.end() ? &it->second : nullptr;
    }

    std::mutex mutex_;
    std::unordered_map<MosaicUIKitHandle, StoredState> objects_;
    MosaicUIKitHandle nextHandle_ = 1;
    size_t presentedWindowCount_ = 0;
    MosaicUIKitPointerEventCallback pointerEventCallback_ = nullptr;
    void* pointerEventContext_ = nullptr;
};

}  // namespace
}  // namespace mosaic::appkit::detail

extern "C" {

void MosaicUIKitPresenterReset(void) {
    mosaic::appkit::detail::UIKitPresenter::shared().reset();
}

MosaicUIKitHandle MosaicUIKitPresenterCreateWindow(MosaicUIKitRect contentRect) {
    return mosaic::appkit::detail::UIKitPresenter::shared().createWindow(contentRect);
}

MosaicUIKitHandle MosaicUIKitPresenterCreateView(MosaicUIKitRect frame) {
    return mosaic::appkit::detail::UIKitPresenter::shared().createView(frame);
}

MosaicUIKitHandle MosaicUIKitPresenterCreateLabel(MosaicUIKitRect frame, const char* utf8Text) {
    return mosaic::appkit::detail::UIKitPresenter::shared().createLabel(frame, utf8Text);
}

MosaicUIKitHandle MosaicUIKitPresenterWindowContentView(MosaicUIKitHandle window) {
    return mosaic::appkit::detail::UIKitPresenter::shared().windowContentView(window);
}

void MosaicUIKitPresenterSetFrame(MosaicUIKitHandle object, MosaicUIKitRect frame) {
    mosaic::appkit::detail::UIKitPresenter::shared().setFrame(object, frame);
}

MosaicUIKitRect MosaicUIKitPresenterFrame(MosaicUIKitHandle object) {
    return mosaic::appkit::detail::UIKitPresenter::shared().frame(object);
}

void MosaicUIKitPresenterAddSubview(MosaicUIKitHandle parent, MosaicUIKitHandle child) {
    mosaic::appkit::detail::UIKitPresenter::shared().addSubview(parent, child);
}

void MosaicUIKitPresenterPlaceSubview(MosaicUIKitHandle parent, MosaicUIKitHandle child,
                                      MosaicUIKitHandle relativeTo, size_t index,
                                      MosaicUIKitSubviewPlacement placement) {
    mosaic::appkit::detail::UIKitPresenter::shared().placeSubview(parent, child, relativeTo, index,
                                                                  placement);
}

void MosaicUIKitPresenterRemoveFromSuperview(MosaicUIKitHandle child) {
    mosaic::appkit::detail::UIKitPresenter::shared().removeFromSuperview(child);
}

size_t MosaicUIKitPresenterSubviewCount(MosaicUIKitHandle parent) {
    return mosaic::appkit::detail::UIKitPresenter::shared().subviewCount(parent);
}

MosaicUIKitHandle MosaicUIKitPresenterSubviewAtIndex(MosaicUIKitHandle parent, size_t index) {
    return mosaic::appkit::detail::UIKitPresenter::shared().subviewAtIndex(parent, index);
}

void MosaicUIKitPresenterSetLabelText(MosaicUIKitHandle label, const char* utf8Text) {
    mosaic::appkit::detail::UIKitPresenter::shared().setLabelText(label, utf8Text);
}

void MosaicUIKitPresenterSetLabelAlignment(MosaicUIKitHandle label, uint64_t alignment) {
    mosaic::appkit::detail::UIKitPresenter::shared().setLabelAlignment(label, alignment);
}

void MosaicUIKitPresenterSetLabelTextRGBA(MosaicUIKitHandle label, double red, double green,
                                           double blue, double alpha) {
    mosaic::appkit::detail::UIKitPresenter::shared().setLabelTextRGBA(label, red, green, blue, alpha);
}

void MosaicUIKitPresenterSetViewImageData(MosaicUIKitHandle object, const void* bytes, size_t length) {
    mosaic::appkit::detail::UIKitPresenter::shared().setViewImageData(object, bytes, length);
}

void MosaicUIKitPresenterSetViewBitmap(MosaicUIKitHandle object, const void* bytes, size_t length,
                                       uint32_t width, uint32_t height, uint32_t bytesPerRow,
                                       MosaicUIKitPixelFormat format) {
    mosaic::appkit::detail::UIKitPresenter::shared().setViewBitmap(
        object, bytes, length, width, height, bytesPerRow, format);
}

void MosaicUIKitPresenterSetViewAlpha(MosaicUIKitHandle object, double alpha) {
    mosaic::appkit::detail::UIKitPresenter::shared().setViewAlpha(object, alpha);
}

void MosaicUIKitPresenterSetViewBackgroundRGBA(MosaicUIKitHandle object, double red, double green,
                                               double blue, double alpha) {
    mosaic::appkit::detail::UIKitPresenter::shared().setViewBackgroundRGBA(object, red, green, blue,
                                                                            alpha);
}

void MosaicUIKitPresenterSetTitle(MosaicUIKitHandle window, const char* utf8Title) {
    mosaic::appkit::detail::UIKitPresenter::shared().setTitle(window, utf8Title);
}

void MosaicUIKitPresenterPresent(MosaicUIKitHandle window) {
    mosaic::appkit::detail::UIKitPresenter::shared().present(window);
}

void MosaicUIKitPresenterHide(MosaicUIKitHandle window) {
    mosaic::appkit::detail::UIKitPresenter::shared().hide(window);
}

void MosaicUIKitPresenterPumpEvents(void) {
    mosaic::appkit::detail::platformWindowPresenter().pumpEvents();
}

void MosaicUIKitPresenterRunEventLoop(void) {
    mosaic::appkit::detail::platformWindowPresenter().runEventLoop();
}

void MosaicUIKitPresenterSetPointerEventCallback(MosaicUIKitPointerEventCallback callback,
                                                  void* context) {
    mosaic::appkit::detail::UIKitPresenter::shared().setPointerEventCallback(callback, context);
}

void MosaicUIKitPresenterDispatchPointerEvent(MosaicUIKitHandle object,
                                               MosaicUIKitPointerPhase phase,
                                               double x, double y, double timestamp) {
    mosaic::appkit::detail::UIKitPresenter::shared().dispatchPointerEvent(
        object, phase, x, y, timestamp);
}

MosaicUIKitObjectKind MosaicUIKitPresenterObjectKind(MosaicUIKitHandle object) {
    return mosaic::appkit::detail::UIKitPresenter::shared().kind(object);
}

MosaicUIKitHandle MosaicUIKitPresenterSuperview(MosaicUIKitHandle object) {
    return mosaic::appkit::detail::UIKitPresenter::shared().superview(object);
}

int MosaicUIKitPresenterIsVisible(MosaicUIKitHandle window) {
    return mosaic::appkit::detail::UIKitPresenter::shared().visible(window) ? 1 : 0;
}

size_t MosaicUIKitPresenterObjectCount(void) {
    return mosaic::appkit::detail::UIKitPresenter::shared().objectCount();
}

size_t MosaicUIKitPresenterPresentedWindowCount(void) {
    return mosaic::appkit::detail::UIKitPresenter::shared().presentedWindowCount();
}

void* MosaicUIKitPresenterHostObject(MosaicUIKitHandle object) {
    return mosaic::appkit::detail::UIKitPresenter::shared().hostObject(object);
}

}  // extern "C"
