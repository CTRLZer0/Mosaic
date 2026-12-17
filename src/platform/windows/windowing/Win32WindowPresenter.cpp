// Mosaic — Win32 presentation backend for AppKit compatibility.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32WindowPresenter.h"
#include "../../../appkit/src/PlatformWindowPresenter.h"

#if defined(_WIN32)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <deque>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <mosaic/graphics/SceneCompositor.h>
#include <mosaic/graphics/SceneGraph.h>
#include <mosaic/graphics/SoftwareSurface.h>

namespace mosaic::appkit::detail {
namespace {

constexpr wchar_t kWindowClassName[] = L"MosaicMacOSGuestWindow";
constexpr wchar_t kDefaultWindowTitle[] = L"Mosaic macOS App";
constexpr DWORD kTopLevelWindowStyle =
    WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN | WS_CLIPSIBLINGS;
constexpr std::size_t kMaxQueuedEvents = 4096;
constexpr std::size_t kPumpBatchSize = 64;

LRESULT CALLBACK windowProcedure(HWND window, UINT message, WPARAM wParam,
                                 LPARAM lParam);

struct WindowState {
    std::wstring title;
    bool hasTitle = false;
    bool presented = false;
    bool topLevel = true;
    bool active = false;
    bool focused = false;
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    std::optional<COLORREF> background;
    graphics::SceneHandle sceneRoot = 0;
    graphics::SoftwareSurface sceneSurface;
    std::vector<uint8_t> bgraBuffer;
    bool sceneDirty = true;
};

ATOM ensureWindowClass() {
    static std::once_flag once;
    static ATOM atom = 0;
    std::call_once(once, [] {
        WNDCLASSEXW windowClass{};
        windowClass.cbSize = sizeof(windowClass);
        windowClass.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
        windowClass.lpfnWndProc = windowProcedure;
        windowClass.hInstance = GetModuleHandleW(nullptr);
        windowClass.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        windowClass.hbrBackground =
            reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
        windowClass.lpszClassName = kWindowClassName;
        atom = RegisterClassExW(&windowClass);
        if (atom == 0 && GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
            atom = 1;
        }
    });
    return atom;
}

int toPixels(double value, int fallback) {
    if (!std::isfinite(value)) return fallback;
    const double rounded = std::round(value);
    if (rounded < static_cast<double>(std::numeric_limits<int>::min()))
        return std::numeric_limits<int>::min();
    if (rounded > static_cast<double>(std::numeric_limits<int>::max()))
        return std::numeric_limits<int>::max();
    return static_cast<int>(rounded);
}

int dimension(double value, int fallback) {
    return std::isfinite(value) && value > 1.0
               ? toPixels(value, fallback)
               : fallback;
}

int positiveDimension(double value, int fallback) {
    return std::isfinite(value) && value >= 1.0
               ? toPixels(value, fallback)
               : fallback;
}

std::wstring utf8ToWide(std::string_view text) {
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(),
                                         static_cast<int>(text.size()),
                                         nullptr, 0);
    if (size <= 0) return {};
    std::wstring wide(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(),
                        static_cast<int>(text.size()), wide.data(), size);
    return wide;
}

BYTE colorByte(double value) {
    if (!std::isfinite(value)) return 0;
    const double clamped = std::clamp(value, 0.0, 1.0);
    return static_cast<BYTE>(std::lround(clamped * 255.0));
}

int primaryScreenHeight() {
    const int height = GetSystemMetrics(SM_CYSCREEN);
    return height > 0 ? height : 768;
}

bool isTopLevelWindow(HWND window) {
    if (window == nullptr) return false;
    const LONG_PTR style = GetWindowLongPtrW(window, GWL_STYLE);
    if ((style & WS_CHILD) != 0) return false;
    return GetParent(window) == nullptr;
}

int lowWordUnsigned(LPARAM value) {
    return static_cast<int>(static_cast<uint16_t>(
        static_cast<uintptr_t>(value) & 0xFFFFu));
}

int highWordUnsigned(LPARAM value) {
    return static_cast<int>(static_cast<uint16_t>(
        (static_cast<uintptr_t>(value) >> 16) & 0xFFFFu));
}

int lowWordSigned(LPARAM value) {
    return static_cast<int>(static_cast<int16_t>(
        static_cast<uint16_t>(static_cast<uintptr_t>(value) & 0xFFFFu)));
}

int highWordSigned(LPARAM value) {
    return static_cast<int>(static_cast<int16_t>(static_cast<uint16_t>(
        (static_cast<uintptr_t>(value) >> 16) & 0xFFFFu)));
}

uint32_t keyModifiers() {
    uint32_t modifiers = 0;
    if ((GetKeyState(VK_SHIFT) & 0x8000) != 0) modifiers |= 1u;
    if ((GetKeyState(VK_CONTROL) & 0x8000) != 0) modifiers |= 2u;
    if ((GetKeyState(VK_MENU) & 0x8000) != 0) modifiers |= 4u;
    return modifiers;
}

BOOL CALLBACK collectChildWindow(HWND window, LPARAM context) {
    try {
        if (context != 0) {
            reinterpret_cast<std::vector<HWND>*>(context)->push_back(window);
        }
    } catch (...) {
    }
    return TRUE;
}

class Win32WindowPresenter final : public PlatformWindowPresenter,
                                   public Win32WindowPresenterApi {
public:
    using EventHook = std::function<void(const Win32WindowEvent&)>;

    ~Win32WindowPresenter() override = default;

    void* createWindow(const WindowRect& contentRect) override {
        if (ensureWindowClass() == 0) return nullptr;
        const int contentWidth = dimension(contentRect.width, 640);
        const int contentHeight = dimension(contentRect.height, 360);
        RECT rect{0, 0, contentWidth, contentHeight};
        AdjustWindowRectEx(&rect, kTopLevelWindowStyle, FALSE, 0);
        const int outerWidth = rect.right - rect.left;
        const int outerHeight = rect.bottom - rect.top;

        int x = CW_USEDEFAULT;
        int y = CW_USEDEFAULT;
        if (std::isfinite(contentRect.x) && std::isfinite(contentRect.y)) {
            const int screenHeight = primaryScreenHeight();
            const double topLeftY =
                static_cast<double>(screenHeight) -
                (contentRect.y + static_cast<double>(contentHeight)) +
                static_cast<double>(rect.top);
            x = toPixels(contentRect.x + static_cast<double>(rect.left),
                         CW_USEDEFAULT);
            y = toPixels(topLeftY, CW_USEDEFAULT);
        }

        HWND window = CreateWindowExW(
            0, kWindowClassName, kDefaultWindowTitle, kTopLevelWindowStyle,
            x, y, outerWidth, outerHeight, nullptr, nullptr,
            GetModuleHandleW(nullptr), this);
        if (window == nullptr) return nullptr;
        {
            std::lock_guard lock(mutex_);
            auto [found, inserted] = windows_.try_emplace(window, WindowState{});
            auto& state = found->second;
            state.topLevel = true;
            if (inserted || state.title.empty()) {
                state.title = kDefaultWindowTitle;
                if (inserted) state.hasTitle = false;
            }
            state.width = contentWidth;
            state.height = contentHeight;
            if (state.sceneRoot == 0) {
                state.sceneRoot = compositor_.createNode(
                    graphics::SceneNodeType::Container,
                    {0.0, 0.0, static_cast<double>(contentWidth),
                     static_cast<double>(contentHeight)});
            } else {
                compositor_.setFrame(
                    state.sceneRoot,
                    {0.0, 0.0, static_cast<double>(contentWidth),
                     static_cast<double>(contentHeight)});
            }
            state.sceneDirty = true;
        }
        return window;
    }

    void* windowContentView(void* window) override {
        return window;
    }

    void* createView(const WindowRect& frame) override {
        const graphics::SceneHandle handle = compositor_.createNode(
            graphics::SceneNodeType::Container,
            {frame.x, frame.y, frame.width, frame.height});
        if (handle == 0) return nullptr;
        {
            std::lock_guard lock(mutex_);
            sceneViews_.emplace(handle, false);
        }
        return reinterpret_cast<void*>(static_cast<uintptr_t>(handle));
    }

    void* createLabel(void*) override {
        const graphics::SceneHandle handle = compositor_.createNode(
            graphics::SceneNodeType::Label, {});
        if (handle == 0) return nullptr;
        {
            std::lock_guard lock(mutex_);
            sceneViews_.emplace(handle, false);
        }
        return reinterpret_cast<void*>(static_cast<uintptr_t>(handle));
    }

    void* createButton(void*, void* guestButton) override {
        const graphics::SceneHandle handle = compositor_.createNode(
            graphics::SceneNodeType::Button, {});
        if (handle == 0) return nullptr;
        if (guestButton != nullptr) {
            compositor_.setTag(
                handle, reinterpret_cast<uint64_t>(guestButton));
        }
        {
            std::lock_guard lock(mutex_);
            sceneViews_.emplace(handle, false);
        }
        return reinterpret_cast<void*>(static_cast<uintptr_t>(handle));
    }

    void bindSemanticHandle(void* object, uint64_t semantic) override {
        if (object == nullptr || semantic == 0) return;
        std::lock_guard lock(mutex_);
        const graphics::SceneHandle handle =
            reinterpret_cast<uint64_t>(object);
        if (!sceneViews_.contains(handle)) return;
        compositor_.setTag(handle, semantic);
    }

    void setViewFrame(void* view, const WindowRect& frame) override {
        if (view == nullptr) return;
        const uint64_t token = reinterpret_cast<uint64_t>(view);
        std::lock_guard lock(mutex_);
        if (sceneViews_.contains(token)) {
            compositor_.setFrame(token, {frame.x, frame.y, frame.width, frame.height});
            markSceneDirtyForHandleLocked(token);
            return;
        }
        HWND handle = static_cast<HWND>(view);
        if (!IsWindow(handle)) return;
        const bool trackedTopLevel =
            windows_.contains(handle) && windows_[handle].topLevel;
        if (!trackedTopLevel) {
            SetWindowPos(handle, nullptr, toPixels(frame.x, 0),
                         toPixels(frame.y, 0), dimension(frame.width, 80),
                         dimension(frame.height, 24),
                         SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }

    void setWindowFrame(void* window, const WindowRect& frame) override {
        HWND handle = static_cast<HWND>(window);
        if (handle == nullptr || !IsWindow(handle)) return;
        if (!isTrackedTopLevelWindow(handle)) {
            setViewFrame(window, frame);
            return;
        }
        applyWindowFrame(handle, frame);
    }

    void addSubview(void* parent, void* child) override {
        if (parent == nullptr || child == nullptr || parent == child) return;
        std::lock_guard lock(mutex_);
        const graphics::SceneHandle childHandle =
            reinterpret_cast<uint64_t>(child);
        if (!sceneViews_.contains(childHandle)) return;
        graphics::SceneHandle parentHandle = 0;
        HWND parentWindow = nullptr;
        const graphics::SceneHandle maybeParent =
            reinterpret_cast<uint64_t>(parent);
        if (sceneViews_.contains(maybeParent)) {
            parentHandle = maybeParent;
        } else {
            HWND handle = static_cast<HWND>(parent);
            const auto found = windows_.find(handle);
            if (found == windows_.end() || found->second.sceneRoot == 0) return;
            parentHandle = found->second.sceneRoot;
            parentWindow = handle;
        }
        if (!compositor_.attach(parentHandle, childHandle)) return;
        compositor_.setHidden(childHandle, false);
        sceneViews_[childHandle] = true;
        if (parentWindow != nullptr) {
            markSceneDirtyWindowLocked(parentWindow);
        } else {
            markSceneDirtyForHandleLocked(childHandle);
        }
    }

    void removeFromSuperview(void* child) override {
        if (child == nullptr) return;
        std::lock_guard lock(mutex_);
        const graphics::SceneHandle childHandle =
            reinterpret_cast<uint64_t>(child);
        if (sceneViews_.contains(childHandle)) {
            HWND owner = windowForSceneHandleLocked(childHandle);
            compositor_.detach(childHandle);
            compositor_.setHidden(childHandle, true);
            sceneViews_[childHandle] = false;
            if (owner != nullptr) markSceneDirtyWindowLocked(owner);
            return;
        }
        HWND childWindow = static_cast<HWND>(child);
        if (childWindow == nullptr || !IsWindow(childWindow)) return;
        const HWND parentWindow = GetParent(childWindow);
        if (parentWindow != nullptr) {
            ShowWindow(childWindow, SW_HIDE);
            SetParent(childWindow, nullptr);
        }
    }

    void setLabelText(void*, void*) override {}

    void setLabelTextUTF8(void* label, std::string_view text) override {
        if (label == nullptr) return;
        {
            std::lock_guard lock(mutex_);
            const graphics::SceneHandle handle =
                reinterpret_cast<uint64_t>(label);
            if (sceneViews_.contains(handle)) {
                compositor_.setText(handle, text);
                markSceneDirtyForHandleLocked(handle);
                return;
            }
        }
        HWND window = static_cast<HWND>(label);
        if (window != nullptr && IsWindow(window)) {
            SetWindowTextW(window, utf8ToWide(text).c_str());
        }
    }

    void setLabelAlignment(void* label, uint64_t alignment) override {
        if (label == nullptr) return;
        {
            std::lock_guard lock(mutex_);
            const graphics::SceneHandle handle =
                reinterpret_cast<uint64_t>(label);
            if (sceneViews_.contains(handle)) {
                const int value = alignment == 1 ? 1 : (alignment == 2 ? 2 : 0);
                compositor_.setTextAlignment(handle, value);
                markSceneDirtyForHandleLocked(handle);
                return;
            }
        }
        HWND window = static_cast<HWND>(label);
        if (!IsWindow(window)) return;
        wchar_t className[64]{};
        if (GetClassNameW(window, className, 64) == 0) return;
        if (lstrcmpiW(className, L"Static") != 0) return;
        const LONG_PTR style = GetWindowLongPtrW(window, GWL_STYLE);
        LONG_PTR updated =
            style & ~static_cast<LONG_PTR>(SS_CENTER | SS_RIGHT);
        if (alignment == 1) updated |= SS_RIGHT;
        else if (alignment == 2) updated |= SS_CENTER;
        if (updated != style) {
            SetWindowLongPtrW(window, GWL_STYLE, updated);
            InvalidateRect(window, nullptr, TRUE);
        }
    }

    void setLabelTextRGBA(void* label, double red, double green, double blue,
                          double alpha) override {
        if (label == nullptr) return;
        graphics::ColorRGBA color{colorByte(red), colorByte(green),
                                  colorByte(blue), colorByte(alpha)};
        std::lock_guard lock(mutex_);
        const graphics::SceneHandle handle = reinterpret_cast<uint64_t>(label);
        if (sceneViews_.contains(handle)) {
            compositor_.setTextColor(handle, color);
            markSceneDirtyForHandleLocked(handle);
        }
    }

    void setLabelFontSize(void* label, double size) override {
        if (label == nullptr) return;
        std::lock_guard lock(mutex_);
        const graphics::SceneHandle handle = reinterpret_cast<uint64_t>(label);
        if (sceneViews_.contains(handle)) {
            compositor_.setFontSize(handle, size);
            markSceneDirtyForHandleLocked(handle);
        }
    }

    void setViewCornerRadius(void* view, double radius) override {
        if (view == nullptr) return;
        std::lock_guard lock(mutex_);
        const graphics::SceneHandle handle = reinterpret_cast<uint64_t>(view);
        if (sceneViews_.contains(handle)) {
            compositor_.setCornerRadius(handle, radius);
            markSceneDirtyForHandleLocked(handle);
        }
    }

    void setViewBorderRGBA(void* view, double red, double green, double blue,
                           double alpha, double width) override {
        if (view == nullptr) return;
        const graphics::ColorRGBA color{colorByte(red), colorByte(green),
                                        colorByte(blue), colorByte(alpha)};
        std::lock_guard lock(mutex_);
        const graphics::SceneHandle handle = reinterpret_cast<uint64_t>(view);
        if (sceneViews_.contains(handle)) {
            compositor_.setBorder(handle, color, width);
            markSceneDirtyForHandleLocked(handle);
        }
    }

    void setViewClipsToBounds(void* view, bool clips) override {
        if (view == nullptr) return;
        std::lock_guard lock(mutex_);
        const graphics::SceneHandle handle = reinterpret_cast<uint64_t>(view);
        if (sceneViews_.contains(handle)) {
            compositor_.setClipsToBounds(handle, clips);
            markSceneDirtyForHandleLocked(handle);
        }
    }

    void setViewAlpha(void* view, double alpha) override {
        if (view == nullptr) return;
        std::lock_guard lock(mutex_);
        const graphics::SceneHandle handle = reinterpret_cast<uint64_t>(view);
        if (sceneViews_.contains(handle)) {
            compositor_.setOpacity(handle, alpha);
            markSceneDirtyForHandleLocked(handle);
        }
    }

    void appendShape(void* view, const graphics::SceneShape& shape) override {
        if (view == nullptr) return;
        std::lock_guard lock(mutex_);
        const graphics::SceneHandle handle =
            reinterpret_cast<uint64_t>(view);
        if (sceneViews_.contains(handle)) {
            if (compositor_.addShape(handle, shape)) {
                markSceneDirtyForHandleLocked(handle);
            }
            return;
        }
        const HWND window = static_cast<HWND>(view);
        const auto found = windows_.find(window);
        if (found != windows_.end() && found->second.sceneRoot != 0) {
            if (compositor_.addShape(found->second.sceneRoot, shape)) {
                markSceneDirtyWindowLocked(window);
            }
        }
    }

    void clearShapes(void* view) override {
        if (view == nullptr) return;
        std::lock_guard lock(mutex_);
        const graphics::SceneHandle handle =
            reinterpret_cast<uint64_t>(view);
        if (sceneViews_.contains(handle)) {
            if (compositor_.clearShapes(handle)) {
                markSceneDirtyForHandleLocked(handle);
            }
            return;
        }
        const HWND window = static_cast<HWND>(view);
        const auto found = windows_.find(window);
        if (found != windows_.end() && found->second.sceneRoot != 0) {
            if (compositor_.clearShapes(found->second.sceneRoot)) {
                markSceneDirtyWindowLocked(window);
            }
        }
    }

    void setViewImageData(void*, const void*, size_t) override {}

    void setViewBitmap(void* view, const void* bytes, size_t length,
                       uint32_t width, uint32_t height, uint32_t bytesPerRow,
                       uint32_t format) override {
        if (view == nullptr || bytes == nullptr || width == 0 || height == 0 ||
            bytesPerRow < width * 4U) {
            return;
        }
        // MOSAIC_UIKIT_PIXEL_FORMAT_RGBA8888 == 2.
        if (format != 2U) return;
        if (static_cast<uint64_t>(bytesPerRow) * height > length) return;
        std::lock_guard lock(mutex_);
        const graphics::SceneHandle handle = reinterpret_cast<uint64_t>(view);
        if (!sceneViews_.contains(handle)) return;
        if (compositor_.setImageRGBA(handle, width, height,
                                     static_cast<const uint8_t*>(bytes),
                                     length, bytesPerRow)) {
            markSceneDirtyForHandleLocked(handle);
        }
    }

    void setViewBackgroundRGBA(void* view, double red, double green,
                               double blue, double alpha) override {
        if (view == nullptr) return;
        const graphics::ColorRGBA color{colorByte(red), colorByte(green),
                                        colorByte(blue), colorByte(alpha)};
        std::lock_guard lock(mutex_);
        const graphics::SceneHandle handle = reinterpret_cast<uint64_t>(view);
        if (sceneViews_.contains(handle)) {
            compositor_.setBackground(handle, color);
            markSceneDirtyForHandleLocked(handle);
            return;
        }
        HWND window = static_cast<HWND>(view);
        if (!IsWindow(window)) return;
        const auto found = windows_.find(window);
        if (found == windows_.end()) return;
        found->second.background =
            RGB(color.r, color.g, color.b);
        if (found->second.sceneRoot != 0) {
            compositor_.setBackground(found->second.sceneRoot, color);
        }
        markSceneDirtyWindowLocked(window);
    }

    void setTitle(void* window, void* title) override {
        HWND handle = static_cast<HWND>(window);
        if (handle == nullptr || !IsWindow(handle)) return;
        if (title != nullptr) {
            const auto* utf8 = static_cast<const char*>(title);
            applyTitle(handle, utf8ToWide(std::string_view(utf8)), true);
            return;
        }
        std::wstring fallback;
        bool useFallback = false;
        {
            std::lock_guard lock(mutex_);
            const auto found = windows_.find(handle);
            if (found == windows_.end() || !found->second.hasTitle) {
                fallback = kDefaultWindowTitle;
                useFallback = true;
            }
        }
        if (useFallback) applyTitle(handle, std::move(fallback), false);
    }

    void setTitleUTF8(void* window, std::string_view title) override {
        if (window == nullptr) return;
        {
            std::lock_guard lock(mutex_);
            const graphics::SceneHandle handle =
                reinterpret_cast<uint64_t>(window);
            if (sceneViews_.contains(handle)) {
                compositor_.setText(handle, title);
                markSceneDirtyForHandleLocked(handle);
                return;
            }
        }
        HWND handle = static_cast<HWND>(window);
        if (handle != nullptr && IsWindow(handle)) {
            applyTitle(handle, utf8ToWide(title), true);
        }
    }

    void present(void* window) override {
        HWND handle = static_cast<HWND>(window);
        if (handle == nullptr || !IsWindow(handle)) return;
        bool newlyPresented = false;
        {
            std::lock_guard lock(mutex_);
            const auto found = windows_.find(handle);
            if (found != windows_.end() && !found->second.presented) {
                found->second.presented = true;
                ++presentedWindowCount_;
                newlyPresented = true;
            }
        }
        ShowWindow(handle, SW_SHOW);
        UpdateWindow(handle);
        if (newlyPresented && GetForegroundWindow() != handle) {
            SetForegroundWindow(handle);
        }
    }

    void hide(void* window) override {
        HWND handle = static_cast<HWND>(window);
        if (handle == nullptr) return;
        {
            std::lock_guard lock(mutex_);
            const auto found = windows_.find(handle);
            if (found != windows_.end() && found->second.presented) {
                found->second.presented = false;
                if (presentedWindowCount_ > 0) --presentedWindowCount_;
            }
        }
        if (IsWindow(handle)) ShowWindow(handle, SW_HIDE);
    }

    void minimize(void* window) override {
        HWND handle = static_cast<HWND>(window);
        if (handle != nullptr && IsWindow(handle))
            ShowWindow(handle, SW_MINIMIZE);
    }

    void restore(void* window) override {
        HWND handle = static_cast<HWND>(window);
        if (handle != nullptr && IsWindow(handle))
            ShowWindow(handle, SW_RESTORE);
    }

    void setZoomed(void* window, bool zoomed) override {
        HWND handle = static_cast<HWND>(window);
        if (handle != nullptr && IsWindow(handle))
            ShowWindow(handle, zoomed ? SW_MAXIMIZE : SW_RESTORE);
    }

    void setFullScreen(void* window, bool entering) override {
        HWND handle = static_cast<HWND>(window);
        if (handle != nullptr && IsWindow(handle))
            ShowWindow(handle, entering ? SW_MAXIMIZE : SW_RESTORE);
    }

    void pumpEvents() override {
        (void)pumpMessageQueue(kPumpBatchSize);
    }

    void runEventLoop() override {
        const DWORD threadId = GetCurrentThreadId();
        eventLoopThreadId_.store(threadId, std::memory_order_release);
        struct ThreadIdReset {
            std::atomic<DWORD>* id;
            ~ThreadIdReset() { id->store(0, std::memory_order_release); }
        } reset{&eventLoopThreadId_};

        while (!stopRequested_.load(std::memory_order_acquire) &&
               !quitReceived_.load(std::memory_order_acquire)) {
            const std::size_t processed = pumpMessageQueue(kPumpBatchSize);
            if (stopRequested_.load(std::memory_order_acquire) ||
                quitReceived_.load(std::memory_order_acquire)) {
                break;
            }
            if (presentedWindowCount() == 0) break;
            if (processed != 0) continue;
            const DWORD wait = MsgWaitForMultipleObjectsEx(
                0, nullptr, 10, QS_ALLINPUT | QS_POSTMESSAGE,
                MWMO_INPUTAVAILABLE);
            if (wait == WAIT_FAILED) Sleep(10);
        }
        // Do not leave a stale WM_QUIT in the thread queue when the loop
        // ends because the last visible window was hidden or destroyed.
        MSG staleQuit{};
        while (PeekMessageW(&staleQuit, nullptr, WM_QUIT, WM_QUIT,
                            PM_REMOVE)) {
        }
    }

    void setHostScene(void*) override {}

    PlatformWindowBackend backend() const override {
        return PlatformWindowBackend::Win32;
    }

    std::size_t presentedWindowCount() const override {
        std::lock_guard lock(mutex_);
        return presentedWindowCount_;
    }

    std::size_t attachedViewCount() const override {
        return compositor_.attachedCount();
    }

    // Win32WindowPresenterApi

    std::vector<Win32WindowEvent> pollEvents(
        std::size_t maxEvents) override {
        if (maxEvents == 0) maxEvents = 1;
        std::vector<Win32WindowEvent> result;
        std::lock_guard lock(eventMutex_);
        const std::size_t count = std::min(maxEvents, events_.size());
        result.reserve(count);
        for (std::size_t index = 0; index < count; ++index) {
            result.push_back(std::move(events_.front()));
            events_.pop_front();
        }
        return result;
    }

    void setEventHook(EventHook hook) override {
        std::shared_ptr<const EventHook> replacement;
        if (hook) {
            try {
                replacement = std::make_shared<const EventHook>(std::move(hook));
            } catch (...) {
                return;
            }
        }
        std::lock_guard lock(eventMutex_);
        eventHook_ = std::move(replacement);
    }

    std::size_t pumpEventsBounded(std::size_t maxMessages) override {
        return pumpMessageQueue(maxMessages);
    }

    void requestStop() override {
        stopRequested_.store(true, std::memory_order_release);
    }

    void stopEventLoop() override {
        requestStop();
    }

    void resetStop() override {
        stopRequested_.store(false, std::memory_order_release);
        quitReceived_.store(false, std::memory_order_release);
    }

    bool isStopRequested() const override {
        return stopRequested_.load(std::memory_order_acquire) ||
               quitReceived_.load(std::memory_order_acquire);
    }

    void quit() override {
        stopRequested_.store(true, std::memory_order_release);
        const DWORD threadId = eventLoopThreadId_.load(std::memory_order_acquire);
        if (threadId == 0) return;
        if (threadId == GetCurrentThreadId()) {
            PostQuitMessage(0);
        } else {
            PostThreadMessageW(threadId, WM_QUIT, 0, 0);
        }
    }

    void center(void* window) override {
        HWND handle = static_cast<HWND>(window);
        if (handle == nullptr || !IsWindow(handle)) return;
        RECT windowRect{};
        if (!GetWindowRect(handle, &windowRect)) return;
        const int width = windowRect.right - windowRect.left;
        const int height = windowRect.bottom - windowRect.top;
        if (width <= 0 || height <= 0) return;
        RECT workArea{};
        if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0)) {
            workArea = {0, 0, GetSystemMetrics(SM_CXSCREEN),
                        GetSystemMetrics(SM_CYSCREEN)};
        }
        const int workWidth = workArea.right - workArea.left;
        const int workHeight = workArea.bottom - workArea.top;
        if (workWidth <= 0 || workHeight <= 0) return;
        const int x =
            workArea.left + (workWidth > width ? (workWidth - width) / 2 : 0);
        const int y =
            workArea.top + (workHeight > height ? (workHeight - height) / 2 : 0);
        SetWindowPos(handle, nullptr, x, y, 0, 0,
                     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }

    void setFrame(void* windowOrView, double x, double y, double width,
                  double height) override {
        if (windowOrView == nullptr) return;
        {
            std::lock_guard lock(mutex_);
            const graphics::SceneHandle sceneHandle =
                reinterpret_cast<uint64_t>(windowOrView);
            if (sceneViews_.contains(sceneHandle)) {
                compositor_.setFrame(sceneHandle,
                                     {x, y, width, height});
                markSceneDirtyForHandleLocked(sceneHandle);
                return;
            }
        }
        HWND handle = static_cast<HWND>(windowOrView);
        if (handle == nullptr || !IsWindow(handle)) return;
        if (isTrackedTopLevelWindow(handle)) {
            applyWindowFrame(handle, WindowRect{x, y, width, height});
        } else {
            setViewFrame(windowOrView, WindowRect{x, y, width, height});
        }
    }

    void setFrameOrigin(void* windowOrView, double x, double y) override {
        if (windowOrView == nullptr) return;
        {
            std::lock_guard lock(mutex_);
            const graphics::SceneHandle sceneHandle =
                reinterpret_cast<uint64_t>(windowOrView);
            if (sceneViews_.contains(sceneHandle)) {
                graphics::SceneRect frame{};
                if (compositor_.frameOf(sceneHandle, frame)) {
                    frame.x = x;
                    frame.y = y;
                    compositor_.setFrame(sceneHandle, frame);
                    markSceneDirtyForHandleLocked(sceneHandle);
                }
                return;
            }
        }
        HWND handle = static_cast<HWND>(windowOrView);
        if (handle == nullptr || !IsWindow(handle)) return;
        if (isTrackedTopLevelWindow(handle)) {
            RECT rect{};
            if (!GetWindowRect(handle, &rect)) return;
            const int height = rect.bottom - rect.top;
            const double topY =
                static_cast<double>(primaryScreenHeight()) -
                (y + static_cast<double>(height));
            SetWindowPos(handle, nullptr, toPixels(x, rect.left),
                         toPixels(topY, rect.top), 0, 0,
                         SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            return;
        }
        SetWindowPos(handle, nullptr, toPixels(x, 0), toPixels(y, 0), 0, 0,
                     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }

    void setBounds(void* view, double x, double y, double width,
                   double height) override {
        setViewFrame(view, WindowRect{x, y, width, height});
    }

    // Window procedure callbacks. These run on the window thread; they only
    // take presenter locks while touching state and never invoke hooks under a
    // lock.

    void onWindowCreated(HWND window, const CREATESTRUCTW* create) {
        if (window == nullptr) return;
        bool topLevel = true;
        std::wstring title(kDefaultWindowTitle);
        int width = 0;
        int height = 0;
        int x = 0;
        int y = 0;
        if (create != nullptr) {
            topLevel = (create->style & WS_CHILD) == 0;
            if (create->lpszName != nullptr) title = create->lpszName;
            x = create->x;
            y = create->y;
            width = create->cx;
            height = create->cy;
        } else {
            topLevel = isTopLevelWindow(window);
        }
        std::lock_guard lock(mutex_);
        auto [found, inserted] = windows_.try_emplace(window, WindowState{});
        found->second.topLevel = topLevel;
        if (inserted || found->second.title.empty()) {
            found->second.title = std::move(title);
            found->second.hasTitle = false;
        }
        found->second.x = x;
        found->second.y = y;
        if (width > 0) found->second.width = width;
        if (height > 0) found->second.height = height;
        if (found->second.sceneRoot == 0) {
            const double rootWidth = width > 0 ? static_cast<double>(width) : 640.0;
            const double rootHeight = height > 0 ? static_cast<double>(height) : 360.0;
            found->second.sceneRoot = compositor_.createNode(
                graphics::SceneNodeType::Container,
                {0.0, 0.0, rootWidth, rootHeight});
        }
        found->second.sceneDirty = true;
    }

    bool onWindowDestroyed(HWND window, bool fallbackTopLevel) {
        bool topLevel = fallbackTopLevel;
        graphics::SceneHandle rootHandle = 0;
        {
            std::lock_guard lock(mutex_);
            const auto found = windows_.find(window);
            if (found != windows_.end()) {
                topLevel = found->second.topLevel;
                rootHandle = found->second.sceneRoot;
                if (found->second.presented && presentedWindowCount_ > 0) {
                    --presentedWindowCount_;
                }
                windows_.erase(found);
            }
            if (rootHandle != 0) {
                compositor_.destroyNode(rootHandle);
                for (auto it = sceneViews_.begin(); it != sceneViews_.end();) {
                    if (!compositor_.contains(it->first)) {
                        it = sceneViews_.erase(it);
                    } else {
                        ++it;
                    }
                }
            }
        }
        return topLevel;
    }

    bool handleWindowMessage(HWND window, UINT message, WPARAM wParam,
                             LPARAM lParam, LRESULT& result) {
        switch (message) {
            case WM_CREATE: {
                const auto* create =
                    reinterpret_cast<const CREATESTRUCTW*>(lParam);
                if (create != nullptr) onWindowCreated(window, create);
                Win32WindowEvent event =
                    makeEvent(Win32WindowEventType::Create, window, wParam,
                              lParam, message);
                if (create != nullptr) {
                    event.x = create->x;
                    event.y = create->y;
                    event.width = create->cx;
                    event.height = create->cy;
                }
                emitEvent(event);
                result = 0;
                return true;
            }
            case WM_SIZE: {
                const int width = lowWordUnsigned(lParam);
                const int height = highWordUnsigned(lParam);
                {
                    std::lock_guard lock(mutex_);
                    const auto found = windows_.find(window);
                    if (found != windows_.end()) {
                        found->second.width = width;
                        found->second.height = height;
                        if (found->second.sceneRoot != 0) {
                            compositor_.setFrame(
                                found->second.sceneRoot,
                                {0.0, 0.0, static_cast<double>(width),
                                 static_cast<double>(height)});
                        }
                        found->second.sceneDirty = true;
                    }
                }
                Win32WindowEvent event =
                    makeEvent(Win32WindowEventType::Size, window, wParam,
                              lParam, message);
                event.width = width;
                event.height = height;
                event.detail = static_cast<uint32_t>(wParam);
                emitEvent(event);
                return false;
            }
            case WM_MOVE: {
                const int x = lowWordSigned(lParam);
                const int y = highWordSigned(lParam);
                {
                    std::lock_guard lock(mutex_);
                    const auto found = windows_.find(window);
                    if (found != windows_.end()) {
                        found->second.x = x;
                        found->second.y = y;
                    }
                }
                Win32WindowEvent event =
                    makeEvent(Win32WindowEventType::Move, window, wParam,
                              lParam, message);
                event.x = x;
                event.y = y;
                emitEvent(event);
                return false;
            }
            case WM_CLOSE: {
                emitEvent(makeEvent(Win32WindowEventType::Close, window,
                                    wParam, lParam, message));
                return false;
            }
            case WM_DESTROY: {
                const bool topLevel = onWindowDestroyed(
                    window, isTopLevelWindow(window));
                Win32WindowEvent event =
                    makeEvent(Win32WindowEventType::Destroy, window, wParam,
                              lParam, message);
                event.topLevel = topLevel;
                emitEvent(event);
                if (topLevel && !hasTrackedTopLevelWindow()) {
                    PostQuitMessage(0);
                }
                result = 0;
                return true;
            }
            case WM_PAINT: {
                PAINTSTRUCT paint{};
                const HDC dc = BeginPaint(window, &paint);
                if (dc != nullptr) {
                    if (!paintSceneWindow(window, dc) &&
                        GetWindow(window, GW_CHILD) == nullptr) {
                        fillBackground(window, dc);
                    }
                    EndPaint(window, &paint);
                }
                emitEvent(makeEvent(Win32WindowEventType::Paint, window,
                                    wParam, lParam, message));
                result = 0;
                return true;
            }
            case WM_ERASEBKGND: {
                emitEvent(makeEvent(
                    Win32WindowEventType::EraseBackground, window, wParam,
                    lParam, message));
                result = 1;
                return true;
            }
            case WM_LBUTTONDOWN:
            case WM_LBUTTONUP:
            case WM_LBUTTONDBLCLK:
            case WM_MOUSEMOVE: {
                Win32WindowEventType type = Win32WindowEventType::MouseMove;
                if (message == WM_LBUTTONDOWN)
                    type = Win32WindowEventType::MouseDown;
                else if (message == WM_LBUTTONUP)
                    type = Win32WindowEventType::MouseUp;
                else if (message == WM_LBUTTONDBLCLK)
                    type = Win32WindowEventType::MouseDoubleClick;
                const int x = lowWordSigned(lParam);
                const int y = highWordSigned(lParam);
                const uint64_t sceneTag = sceneTagAt(window, x, y);
                uint64_t clickTag = 0;
                if (message == WM_LBUTTONDOWN ||
                    message == WM_LBUTTONDBLCLK) {
                    std::lock_guard lock(mutex_);
                    pressedSceneWindow_ = window;
                    pressedSceneTag_ = sceneTag;
                } else if (message == WM_LBUTTONUP) {
                    std::lock_guard lock(mutex_);
                    if (pressedSceneWindow_ == window &&
                        pressedSceneTag_ != 0 &&
                        pressedSceneTag_ == sceneTag) {
                        clickTag = sceneTag;
                    }
                    pressedSceneWindow_ = nullptr;
                    pressedSceneTag_ = 0;
                }
                Win32WindowEvent event =
                    makeEvent(type, window, wParam, lParam, message);
                event.source = window;
                event.x = x;
                event.y = y;
                event.sceneTag = sceneTag;
                event.modifiers = static_cast<uint32_t>(wParam);
                emitEvent(event);
                if (clickTag != 0) {
                    Win32WindowEvent click = makeEvent(
                        Win32WindowEventType::Click, window, wParam, lParam,
                        message);
                    click.source = window;
                    click.x = x;
                    click.y = y;
                    click.sceneTag = clickTag;
                    click.modifiers = static_cast<uint32_t>(wParam);
                    emitEvent(click);
                }
                return false;
            }
            case WM_KEYDOWN:
            case WM_KEYUP: {
                Win32WindowEvent event = makeEvent(
                    message == WM_KEYDOWN
                        ? Win32WindowEventType::KeyDown
                        : Win32WindowEventType::KeyUp,
                    window, wParam, lParam, message);
                event.source = window;
                event.virtualKey = static_cast<uint32_t>(wParam);
                event.modifiers = keyModifiers();
                event.detail = static_cast<uint32_t>(
                    static_cast<uintptr_t>(lParam) & 0xFFFFu);
                emitEvent(event);
                return false;
            }
            case WM_CHAR: {
                Win32WindowEvent event =
                    makeEvent(Win32WindowEventType::Character, window, wParam,
                              lParam, message);
                event.source = window;
                event.character = static_cast<uint32_t>(wParam);
                event.modifiers = keyModifiers();
                event.detail = static_cast<uint32_t>(
                    static_cast<uintptr_t>(lParam) & 0xFFFFu);
                emitEvent(event);
                return false;
            }
            case WM_ACTIVATE: {
                const uint32_t state = static_cast<uint32_t>(LOWORD(wParam));
                {
                    std::lock_guard lock(mutex_);
                    const auto found = windows_.find(window);
                    if (found != windows_.end()) {
                        found->second.active = state != WA_INACTIVE;
                    }
                }
                Win32WindowEvent event =
                    makeEvent(Win32WindowEventType::Activate, window, wParam,
                              lParam, message);
                event.active = state != WA_INACTIVE;
                event.detail = state;
                emitEvent(event);
                return false;
            }
            case WM_ACTIVATEAPP: {
                Win32WindowEvent event =
                    makeEvent(Win32WindowEventType::ActivateApp, window,
                              wParam, lParam, message);
                event.active = wParam != 0;
                emitEvent(event);
                return false;
            }
            case WM_SETFOCUS:
            case WM_KILLFOCUS: {
                const bool focused = message == WM_SETFOCUS;
                {
                    std::lock_guard lock(mutex_);
                    const auto found = windows_.find(window);
                    if (found != windows_.end()) {
                        found->second.focused = focused;
                    }
                }
                Win32WindowEvent event = makeEvent(
                    focused ? Win32WindowEventType::FocusGained
                            : Win32WindowEventType::FocusLost,
                    window, wParam, lParam, message);
                event.active = focused;
                event.source = reinterpret_cast<void*>(wParam);
                emitEvent(event);
                return false;
            }
            case WM_COMMAND: {
                Win32WindowEvent event =
                    makeEvent(Win32WindowEventType::Command, window, wParam,
                              lParam, message);
                event.commandId =
                    static_cast<uint32_t>(LOWORD(wParam));
                event.notificationCode =
                    static_cast<uint32_t>(HIWORD(wParam));
                event.source = reinterpret_cast<void*>(lParam);
                emitEvent(event);
                return false;
            }
            default:
                return false;
        }
    }

private:
    uint64_t sceneTagAt(HWND window, int x, int y) const {
        std::lock_guard lock(mutex_);
        const auto found = windows_.find(window);
        if (found == windows_.end() || found->second.sceneRoot == 0) return 0;
        uint64_t tag = 0;
        if (!compositor_.hitTest(found->second.sceneRoot,
                                 static_cast<double>(x),
                                 static_cast<double>(y), tag)) {
            return 0;
        }
        return tag;
    }

    HWND windowForSceneHandleLocked(graphics::SceneHandle handle) const {
        const graphics::SceneHandle root = compositor_.rootOf(handle);
        for (const auto& [window, state] : windows_) {
            if (state.sceneRoot == root && root != 0) return window;
        }
        return nullptr;
    }

    void markSceneDirtyWindowLocked(HWND window) {
        const auto found = windows_.find(window);
        if (found == windows_.end()) return;
        found->second.sceneDirty = true;
        if (IsWindow(window)) InvalidateRect(window, nullptr, FALSE);
    }

    void markSceneDirtyForHandleLocked(graphics::SceneHandle handle) {
        if (HWND window = windowForSceneHandleLocked(handle);
            window != nullptr) {
            markSceneDirtyWindowLocked(window);
        }
    }

    bool paintSceneWindow(HWND window, HDC dc) {
        std::lock_guard lock(mutex_);
        const auto found = windows_.find(window);
        if (found == windows_.end() || found->second.sceneRoot == 0) return false;
        auto& state = found->second;
        RECT client{};
        if (!GetClientRect(window, &client)) return false;
        const int width = client.right - client.left;
        const int height = client.bottom - client.top;
        if (width <= 0 || height <= 0) return true;
        if (state.sceneSurface.width() != static_cast<uint32_t>(width) ||
            state.sceneSurface.height() != static_cast<uint32_t>(height)) {
            if (!state.sceneSurface.resize(static_cast<uint32_t>(width),
                                           static_cast<uint32_t>(height))) {
                return false;
            }
            state.sceneDirty = true;
        }
        compositor_.setFrame(state.sceneRoot,
                             {0.0, 0.0, static_cast<double>(width),
                              static_cast<double>(height)});
        if (state.sceneDirty || state.bgraBuffer.size() !=
                static_cast<size_t>(width) * static_cast<size_t>(height) * 4U) {
            graphics::ColorRGBA clear{255, 255, 255, 255};
            if (state.background.has_value()) {
                clear = {GetRValue(*state.background),
                         GetGValue(*state.background),
                         GetBValue(*state.background), 255};
            }
            if (!compositor_.render(state.sceneRoot, state.sceneSurface, clear)) {
                return false;
            }
            state.bgraBuffer.resize(static_cast<size_t>(width) *
                                    static_cast<size_t>(height) * 4U);
            const auto source = state.sceneSurface.bytes();
            const size_t rowBytes = state.sceneSurface.rowBytes();
            for (int y = 0; y < height; ++y) {
                const uint8_t* src =
                    source.data() + static_cast<size_t>(y) * rowBytes;
                uint8_t* dst = state.bgraBuffer.data() +
                               static_cast<size_t>(y) *
                                   static_cast<size_t>(width) * 4U;
                for (int x = 0; x < width; ++x) {
                    dst[x * 4 + 0] = src[x * 4 + 2];
                    dst[x * 4 + 1] = src[x * 4 + 1];
                    dst[x * 4 + 2] = src[x * 4 + 0];
                    dst[x * 4 + 3] = src[x * 4 + 3];
                }
            }
            state.sceneDirty = false;
        }
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = width;
        info.bmiHeader.biHeight = -height;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        SetDIBitsToDevice(dc, 0, 0, static_cast<DWORD>(width),
                          static_cast<DWORD>(height), 0, 0, 0,
                          static_cast<UINT>(height),
                          state.bgraBuffer.data(), &info, DIB_RGB_COLORS);
        return true;
    }

    bool isTrackedTopLevelWindow(HWND handle) const {
        std::lock_guard lock(mutex_);
        const auto found = windows_.find(handle);
        return found != windows_.end() && found->second.topLevel;
    }

    bool hasTrackedTopLevelWindow() const {
        std::lock_guard lock(mutex_);
        for (const auto& [handle, state] : windows_) {
            (void)handle;
            if (state.topLevel) return true;
        }
        return false;
    }

    void applyTitle(HWND handle, std::wstring title, bool explicitTitle) {
        SetWindowTextW(handle, title.c_str());
        std::lock_guard lock(mutex_);
        const auto found = windows_.find(handle);
        if (found != windows_.end()) {
            found->second.title = std::move(title);
            found->second.hasTitle = explicitTitle;
        }
    }

    void applyWindowFrame(HWND handle, const WindowRect& frame) {
        RECT current{};
        int currentWidth = 640;
        int currentHeight = 360;
        if (GetWindowRect(handle, &current)) {
            if (current.right > current.left)
                currentWidth = current.right - current.left;
            if (current.bottom > current.top)
                currentHeight = current.bottom - current.top;
        }
        const int width = positiveDimension(frame.width, currentWidth);
        const int height = positiveDimension(frame.height, currentHeight);
        const double frameY = std::isfinite(frame.y) ? frame.y : 0.0;
        const double frameHeight =
            std::isfinite(frame.height) && frame.height >= 1.0
                ? frame.height
                : static_cast<double>(height);
        const double topY = static_cast<double>(primaryScreenHeight()) -
                            (frameY + frameHeight);
        SetWindowPos(handle, nullptr, toPixels(frame.x, current.left),
                     toPixels(topY, current.top), width, height,
                     SWP_NOZORDER | SWP_NOACTIVATE);
    }

    void fillBackground(HWND window, HDC dc) const {
        RECT client{};
        if (dc == nullptr || !GetClientRect(window, &client)) return;
        bool hasColor = false;
        COLORREF color = 0;
        {
            std::lock_guard lock(mutex_);
            const auto found = windows_.find(window);
            if (found != windows_.end() &&
                found->second.background.has_value()) {
                hasColor = true;
                color = *found->second.background;
            }
        }
        HBRUSH brush = nullptr;
        bool owned = false;
        if (hasColor) {
            brush = CreateSolidBrush(color);
            owned = brush != nullptr;
        }
        if (brush == nullptr) brush = GetSysColorBrush(COLOR_WINDOW);
        if (brush != nullptr) FillRect(dc, &client, brush);
        if (owned && brush != nullptr) DeleteObject(brush);
    }

    Win32WindowEvent makeEvent(Win32WindowEventType type, HWND window,
                               WPARAM wParam, LPARAM lParam,
                               UINT message) const {
        Win32WindowEvent event;
        event.type = type;
        event.window = window;
        event.timestampMs = GetTickCount64();
        event.nativeMessage = static_cast<uint32_t>(message);
        event.wParam = static_cast<uintptr_t>(wParam);
        event.lParam = static_cast<intptr_t>(lParam);
        event.topLevel = isTopLevelWindow(window);
        return event;
    }

    void emitEvent(const Win32WindowEvent& event) {
        std::shared_ptr<const EventHook> hook;
        {
            std::lock_guard lock(eventMutex_);
            hook = eventHook_;
            try {
                if (events_.size() >= kMaxQueuedEvents) events_.pop_front();
                events_.push_back(event);
            } catch (...) {
            }
        }
        if (hook && *hook) {
            try {
                (*hook)(event);
            } catch (...) {
            }
        }
    }

    std::size_t pumpMessageQueue(std::size_t maxMessages) {
        if (maxMessages == 0) return 0;
        std::size_t processed = 0;
        while (processed < maxMessages) {
            MSG message{};
            if (!PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) break;
            ++processed;
            if (message.message == WM_QUIT) {
                quitReceived_.store(true, std::memory_order_release);
                stopRequested_.store(true, std::memory_order_release);
                Win32WindowEvent event;
                event.type = Win32WindowEventType::Quit;
                event.window = reinterpret_cast<void*>(message.hwnd);
                event.timestampMs = GetTickCount64();
                event.nativeMessage =
                    static_cast<uint32_t>(message.message);
                event.wParam = static_cast<uintptr_t>(message.wParam);
                event.lParam = static_cast<intptr_t>(message.lParam);
                event.detail = static_cast<uint32_t>(message.wParam);
                emitEvent(event);
                break;
            }
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        return processed;
    }

    static HWND createControl(const wchar_t* className, const wchar_t* title,
                              const WindowRect& frame, DWORD style) {
        HWND control = CreateWindowExW(
            0, className, title != nullptr ? title : L"",
            WS_POPUP | WS_CLIPSIBLINGS | style, toPixels(frame.x, 0),
            toPixels(frame.y, 0), dimension(frame.width, 80),
            dimension(frame.height, 24), nullptr, nullptr,
            GetModuleHandleW(nullptr), nullptr);
        if (control != nullptr) {
            SendMessageW(
                control, WM_SETFONT,
                reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)),
                FALSE);
        }
        return control;
    }

    mutable std::mutex mutex_;
    graphics::SceneCompositor compositor_;
    std::unordered_map<graphics::SceneHandle, bool> sceneViews_;
    std::unordered_map<HWND, WindowState> windows_;
    HWND pressedSceneWindow_ = nullptr;
    uint64_t pressedSceneTag_ = 0;
    std::size_t presentedWindowCount_ = 0;

    mutable std::mutex eventMutex_;
    std::deque<Win32WindowEvent> events_;
    std::shared_ptr<const EventHook> eventHook_;

    std::atomic<bool> stopRequested_{false};
    std::atomic<bool> quitReceived_{false};
    std::atomic<DWORD> eventLoopThreadId_{0};
};

LRESULT CALLBACK windowProcedure(HWND window, UINT message,
                                 WPARAM wParam, LPARAM lParam) {
    try {
        if (message == WM_NCCREATE) {
            const auto* create =
                reinterpret_cast<const CREATESTRUCTW*>(lParam);
            if (create != nullptr) {
                SetWindowLongPtrW(
                    window, GWLP_USERDATA,
                    reinterpret_cast<LONG_PTR>(create->lpCreateParams));
                if (auto* presenter =
                        static_cast<Win32WindowPresenter*>(
                            create->lpCreateParams);
                    presenter != nullptr) {
                    presenter->onWindowCreated(window, create);
                }
            }
            return DefWindowProcW(window, message, wParam, lParam);
        }

        auto* presenter = reinterpret_cast<Win32WindowPresenter*>(
            GetWindowLongPtrW(window, GWLP_USERDATA));
        if (presenter != nullptr) {
            LRESULT result = 0;
            if (presenter->handleWindowMessage(window, message, wParam,
                                               lParam, result)) {
                return result;
            }
        } else if (message == WM_DESTROY) {
            if (isTopLevelWindow(window)) {
                PostQuitMessage(0);
                return 0;
            }
        }
        if (message == WM_NCDESTROY) {
            SetWindowLongPtrW(window, GWLP_USERDATA, 0);
        }
        return DefWindowProcW(window, message, wParam, lParam);
    } catch (...) {
        return DefWindowProcW(window, message, wParam, lParam);
    }
}

Win32WindowPresenter& presenterInstance() {
    static Win32WindowPresenter presenter;
    return presenter;
}

}  // namespace

PlatformWindowPresenter& platformWindowPresenter() {
    return presenterInstance();
}

Win32WindowPresenterApi* win32WindowPresenterApi() {
    return &presenterInstance();
}

}  // namespace mosaic::appkit::detail

#endif
