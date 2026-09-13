// Mosaic — Win32 presentation backend for AppKit compatibility.
// SPDX-License-Identifier: AGPL-3.0-only
#include "../../../appkit/src/PlatformWindowPresenter.h"

#if defined(_WIN32)

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <algorithm>
#include <mutex>
#include <string>
#include <vector>

namespace mosaic::appkit::detail {
namespace {

constexpr wchar_t kWindowClassName[] = L"MosaicMacOSGuestWindow";

LRESULT CALLBACK windowProcedure(HWND window, UINT message,
                                 WPARAM wParam, LPARAM lParam) {
    if (message == WM_DESTROY) {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

ATOM ensureWindowClass() {
    static std::once_flag once;
    static ATOM atom = 0;
    std::call_once(once, [] {
        WNDCLASSEXW windowClass{};
        windowClass.cbSize = sizeof(windowClass);
        windowClass.style = CS_HREDRAW | CS_VREDRAW;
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

int dimension(double value, int fallback) {
    return value > 1.0 ? static_cast<int>(value) : fallback;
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

class Win32WindowPresenter final : public PlatformWindowPresenter {
public:
    void* createWindow(const WindowRect& contentRect) override {
        if (ensureWindowClass() == 0) return nullptr;
        RECT rect{0, 0, dimension(contentRect.width, 640),
                  dimension(contentRect.height, 360)};
        AdjustWindowRectEx(&rect, WS_OVERLAPPEDWINDOW, FALSE, 0);
        HWND window = CreateWindowExW(
            0, kWindowClassName, L"Mosaic macOS App",
            WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
            rect.right - rect.left, rect.bottom - rect.top,
            nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (window != nullptr) windows_.push_back(window);
        return window;
    }

    void* windowContentView(void* window) override {
        return window;
    }

    void* createView(const WindowRect& frame) override {
        return createControl(L"STATIC", L"", frame, SS_LEFT);
    }

    void* createLabel(void*) override {
        return createControl(L"STATIC", L"", {}, SS_LEFT);
    }

    void* createButton(void*, void*) override {
        return createControl(L"BUTTON", L"Button", {}, BS_PUSHBUTTON);
    }

    void setViewFrame(void* view, const WindowRect& frame) override {
        HWND handle = static_cast<HWND>(view);
        if (handle == nullptr) return;
        SetWindowPos(handle, nullptr, static_cast<int>(frame.x),
                     static_cast<int>(frame.y), dimension(frame.width, 80),
                     dimension(frame.height, 24), SWP_NOZORDER | SWP_NOACTIVATE);
    }

    void addSubview(void* parent, void* child) override {
        HWND parentWindow = static_cast<HWND>(parent);
        HWND childWindow = static_cast<HWND>(child);
        if (parentWindow == nullptr || childWindow == nullptr) return;
        SetParent(childWindow, parentWindow);
        LONG_PTR style = GetWindowLongPtrW(childWindow, GWL_STYLE);
        SetWindowLongPtrW(childWindow, GWL_STYLE,
                          (style | WS_CHILD | WS_VISIBLE) & ~WS_POPUP);
        ++attachedViewCount_;
    }

    void setLabelText(void*, void*) override {}

    void setLabelTextUTF8(void* label, std::string_view text) override {
        HWND handle = static_cast<HWND>(label);
        if (handle == nullptr) return;
        const auto wide = utf8ToWide(text);
        SetWindowTextW(handle, wide.c_str());
    }

    void setLabelAlignment(void*, uint64_t) override {}

    void setTitle(void* window, void*) override {
        HWND handle = static_cast<HWND>(window);
        if (handle != nullptr) SetWindowTextW(handle, L"Mosaic macOS App");
    }

    void setTitleUTF8(void* window, std::string_view title) override {
        HWND handle = static_cast<HWND>(window);
        if (handle == nullptr) return;
        const auto wide = utf8ToWide(title);
        SetWindowTextW(handle, wide.c_str());
    }

    void present(void* window) override {
        HWND handle = static_cast<HWND>(window);
        if (handle == nullptr) return;
        ShowWindow(handle, SW_SHOWNORMAL);
        UpdateWindow(handle);
        SetForegroundWindow(handle);
        ++presentedWindowCount_;
    }

    void hide(void* window) override {
        HWND handle = static_cast<HWND>(window);
        if (handle != nullptr) ShowWindow(handle, SW_HIDE);
    }

    void minimize(void* window) override {
        HWND handle = static_cast<HWND>(window);
        if (handle != nullptr) ShowWindow(handle, SW_MINIMIZE);
    }

    void restore(void* window) override {
        HWND handle = static_cast<HWND>(window);
        if (handle != nullptr) ShowWindow(handle, SW_RESTORE);
    }

    void setZoomed(void* window, bool zoomed) override {
        HWND handle = static_cast<HWND>(window);
        if (handle != nullptr) ShowWindow(handle, zoomed ? SW_MAXIMIZE : SW_RESTORE);
    }

    void setFullScreen(void* window, bool entering) override {
        HWND handle = static_cast<HWND>(window);
        if (handle != nullptr) ShowWindow(handle, entering ? SW_MAXIMIZE : SW_RESTORE);
    }

    void runEventLoop() override {
        MSG message{};
        while (GetMessageW(&message, nullptr, 0, 0) > 0) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }

    void setHostScene(void*) override {}

    PlatformWindowBackend backend() const override {
        return PlatformWindowBackend::Win32;
    }

    size_t presentedWindowCount() const override {
        return presentedWindowCount_;
    }

    size_t attachedViewCount() const override {
        return attachedViewCount_;
    }

private:
    static HWND createControl(const wchar_t* className, const wchar_t* title,
                              const WindowRect& frame, DWORD style) {
        return CreateWindowExW(
            0, className, title, WS_CHILD | style,
            static_cast<int>(frame.x), static_cast<int>(frame.y),
            dimension(frame.width, 80), dimension(frame.height, 24),
            GetDesktopWindow(), nullptr, GetModuleHandleW(nullptr), nullptr);
    }

    std::vector<HWND> windows_;
    size_t presentedWindowCount_ = 0;
    size_t attachedViewCount_ = 0;
};

}  // namespace

PlatformWindowPresenter& platformWindowPresenter() {
    static Win32WindowPresenter presenter;
    return presenter;
}

}  // namespace mosaic::appkit::detail

#endif
