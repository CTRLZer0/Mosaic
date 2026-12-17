// Mosaic — Win32 window presenter host event/control API.
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace mosaic::appkit::detail {

enum class Win32WindowEventType : std::uint32_t {
    Create,
    Destroy,
    Close,
    Size,
    Move,
    Paint,
    EraseBackground,
    MouseDown,
    MouseUp,
    MouseDoubleClick,
    Click,
    MouseMove,
    KeyDown,
    KeyUp,
    Character,
    Activate,
    ActivateApp,
    FocusGained,
    FocusLost,
    Command,
    Quit,
};

struct Win32WindowEvent {
    Win32WindowEventType type = Win32WindowEventType::Create;
    void* window = nullptr;
    void* source = nullptr;
    std::uint64_t timestampMs = 0;
    std::uint32_t nativeMessage = 0;
    std::uintptr_t wParam = 0;
    std::intptr_t lParam = 0;
    std::int32_t x = 0;
    std::int32_t y = 0;
    std::int32_t width = 0;
    std::int32_t height = 0;
    std::uint32_t modifiers = 0;
    std::uint32_t virtualKey = 0;
    std::uint32_t character = 0;
    std::uint32_t detail = 0;
    std::uint32_t commandId = 0;
    std::uint32_t notificationCode = 0;
    // Semantic guest token of the scene node under a pointer event, or the
    // interactive node tag that completed a press/release Click.
    std::uint64_t sceneTag = 0;
    bool active = false;
    bool topLevel = false;
};

// Optional host-side extensions for the Win32 PlatformWindowPresenter.
// The AppKit runtime can keep using PlatformWindowPresenter::pumpEvents() and
// the other virtual methods; this API exposes event polling and the small set
// of Win32-only window operations that do not exist on the neutral interface.
class Win32WindowPresenterApi {
public:
    virtual ~Win32WindowPresenterApi() = default;

    virtual std::vector<Win32WindowEvent> pollEvents(
        std::size_t maxEvents = 64) = 0;
    virtual void setEventHook(
        std::function<void(const Win32WindowEvent&)> hook) = 0;
    virtual std::size_t pumpEventsBounded(std::size_t maxMessages = 64) = 0;

    virtual void requestStop() = 0;
    virtual void stopEventLoop() = 0;
    virtual void resetStop() = 0;
    virtual bool isStopRequested() const = 0;
    virtual void quit() = 0;

    virtual void center(void* window) = 0;
    virtual void setFrame(void* windowOrView, double x, double y,
                          double width, double height) = 0;
    virtual void setFrameOrigin(void* windowOrView, double x, double y) = 0;
    virtual void setBounds(void* view, double x, double y, double width,
                           double height) = 0;
};

Win32WindowPresenterApi* win32WindowPresenterApi();

}  // namespace mosaic::appkit::detail
