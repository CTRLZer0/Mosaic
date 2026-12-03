#include <TargetConditionals.h>

#if TARGET_OS_OSX && !TARGET_OS_MACCATALYST

#import <AppKit/AppKit.h>
#import <objc/message.h>

#include <algorithm>
#include <string_view>
#include <unordered_set>
#include <vector>

#include "PlatformWindowPresenter.h"
#include <mosaic/appkit/UIKitPresenter.h>

@interface MosaicFlippedView : NSView
@property(nonatomic) MosaicUIKitHandle mosaicUIKitHandle;
@end
@implementation MosaicFlippedView
- (BOOL)isFlipped { return YES; }
- (BOOL)acceptsFirstMouse:(NSEvent*)event { (void)event; return YES; }
- (void)dispatchPointer:(NSEvent*)event phase:(MosaicUIKitPointerPhase)phase {
    if (self.mosaicUIKitHandle == 0) return;
    NSPoint point = [self convertPoint:event.locationInWindow fromView:nil];
    MosaicUIKitPresenterDispatchPointerEvent(self.mosaicUIKitHandle, phase, point.x, point.y,
                                              event.timestamp);
}
- (void)mouseDown:(NSEvent*)event { [self dispatchPointer:event phase:MOSAIC_UIKIT_POINTER_BEGAN]; }
- (void)mouseDragged:(NSEvent*)event { [self dispatchPointer:event phase:MOSAIC_UIKIT_POINTER_MOVED]; }
- (void)mouseUp:(NSEvent*)event { [self dispatchPointer:event phase:MOSAIC_UIKIT_POINTER_ENDED]; }
@end

// UIKit UILabel is non-interactive by default. AppKit NSTextField otherwise wins
// hit-testing and swallows clicks before they can reach the semantic UIView below.
@interface MosaicPassiveLabel : NSTextField
@end
@implementation MosaicPassiveLabel
- (NSView*)hitTest:(NSPoint)point { (void)point; return nil; }
@end

@interface MosaicCocoaButtonProxy : NSObject
@property(nonatomic, unsafe_unretained) id guestButton;
- (void)activate:(id)sender;
@end
@implementation MosaicCocoaButtonProxy
- (void)activate:(id)sender {
    if (self.guestButton != nil) {
        reinterpret_cast<void (*)(id, SEL, id)>(objc_msgSend)(
            self.guestButton, sel_registerName("performClick:"), sender);
    }
}
@end

namespace mosaic::appkit::detail {
namespace {

NSRect rect(const WindowRect& frame) {
    return NSMakeRect(frame.x, frame.y, std::max(0.0, frame.width),
                      std::max(0.0, frame.height));
}

NSString* stringFromUTF8(std::string_view text) {
    NSString* value = [[NSString alloc] initWithBytes:text.data()
                                               length:text.size()
                                             encoding:NSUTF8StringEncoding];
    return value != nil ? value : @"";
}

class CocoaWindowPresenter final : public PlatformWindowPresenter {
public:
    ~CocoaWindowPresenter() override {
        for (void* object : retainedObjects_) {
            CFRelease(static_cast<CFTypeRef>(object));
        }
    }

    void* createWindow(const WindowRect& contentRect) override {
        NSApplication* app = NSApplication.sharedApplication;
        if (!applicationReady_) {
            if (app.activationPolicy != NSApplicationActivationPolicyRegular)
                [app setActivationPolicy:NSApplicationActivationPolicyRegular];
            [app finishLaunching];
            applicationReady_ = true;
        }
        NSRect content = rect(contentRect);
        if (content.size.width < 1) content.size.width = 320;
        if (content.size.height < 1) content.size.height = 568;
        NSWindowStyleMask style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                  NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable;
        NSWindow* window = [[NSWindow alloc] initWithContentRect:content
                                                       styleMask:style
                                                         backing:NSBackingStoreBuffered
                                                           defer:NO];
        window.releasedWhenClosed = NO;
        window.title = @"Mosaic UIKit guest";
        window.backgroundColor = NSColor.windowBackgroundColor;
        MosaicFlippedView* contentView = [[MosaicFlippedView alloc]
            initWithFrame:NSMakeRect(0, 0, content.size.width, content.size.height)];
        contentView.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
        window.contentView = contentView;
        [window center];
        return retainObject(window);
    }

    void* windowContentView(void* window) override {
        if (window == nullptr) return nullptr;
        return (__bridge void*)((__bridge NSWindow*)window).contentView;
    }

    void* createView(const WindowRect& frame) override {
        MosaicFlippedView* view = [[MosaicFlippedView alloc] initWithFrame:rect(frame)];
        return retainObject(view);
    }

    void* createLabel(void* text) override {
        NSString* value = text == nullptr ? @"" : (__bridge NSString*)text;
        MosaicPassiveLabel* label = [MosaicPassiveLabel labelWithString:value];
        label.lineBreakMode = NSLineBreakByWordWrapping;
        label.maximumNumberOfLines = 0;
        return retainObject(label);
    }

    void bindSemanticHandle(void* object, uint64_t handle) override {
        if (object == nullptr || ![(__bridge id)object isKindOfClass:MosaicFlippedView.class]) return;
        ((__bridge MosaicFlippedView*)object).mosaicUIKitHandle = handle;
    }

    void* createButton(void* title, void* guestButton) override {
        NSString* value = title == nullptr ? @"" : (__bridge NSString*)title;
        MosaicCocoaButtonProxy* proxy = [[MosaicCocoaButtonProxy alloc] init];
        proxy.guestButton = (__bridge id)guestButton;
        NSButton* button = [NSButton buttonWithTitle:value target:proxy action:@selector(activate:)];
        retainedProxies_.push_back(retainObject(proxy));
        return retainObject(button);
    }

    void setViewFrame(void* view, const WindowRect& frame) override {
        if (view != nullptr) [(__bridge NSView*)view setFrame:rect(frame)];
    }

    void setWindowFrame(void* window, const WindowRect& frame) override {
        if (window == nullptr) return;
        NSWindow* nativeWindow = (__bridge NSWindow*)window;
        [nativeWindow setContentSize:NSMakeSize(std::max(1.0, frame.width),
                                                std::max(1.0, frame.height))];
    }

    void addSubview(void* parent, void* child) override {
        placeSubview(parent, child, nullptr, 0, PlatformSubviewPlacement::Front);
    }

    void placeSubview(void* parent, void* child, void* relativeTo, size_t index,
                      PlatformSubviewPlacement placement) override {
        if (parent == nullptr || child == nullptr) return;
        NSView* parentView = (__bridge NSView*)parent;
        NSView* childView = (__bridge NSView*)child;
        const bool newlyAttached = childView.superview == nil;
        NSView* relative = relativeTo == nullptr ? nil : (__bridge NSView*)relativeTo;
        if (relative != nil && relative.superview != parentView) relative = nil;

        switch (placement) {
            case PlatformSubviewPlacement::Above:
                [parentView addSubview:childView positioned:NSWindowAbove relativeTo:relative];
                break;
            case PlatformSubviewPlacement::Below:
                [parentView addSubview:childView positioned:NSWindowBelow relativeTo:relative];
                break;
            case PlatformSubviewPlacement::Back:
                [parentView addSubview:childView positioned:NSWindowBelow relativeTo:nil];
                break;
            case PlatformSubviewPlacement::AtIndex: {
                NSArray<NSView*>* siblings = parentView.subviews;
                if (index == 0) {
                    [parentView addSubview:childView positioned:NSWindowBelow relativeTo:nil];
                } else if (index >= siblings.count) {
                    [parentView addSubview:childView positioned:NSWindowAbove relativeTo:nil];
                } else {
                    NSView* anchor = siblings[index];
                    if (anchor == childView && index + 1 < siblings.count) anchor = siblings[index + 1];
                    [parentView addSubview:childView positioned:NSWindowBelow relativeTo:anchor];
                }
                break;
            }
            case PlatformSubviewPlacement::Front:
                [parentView addSubview:childView positioned:NSWindowAbove relativeTo:nil];
                break;
        }
        if (newlyAttached) ++attachedViewCount_;
    }

    void removeFromSuperview(void* child) override {
        if (child == nullptr) return;
        NSView* childView = (__bridge NSView*)child;
        if (childView.superview != nil && attachedViewCount_ != 0) --attachedViewCount_;
        [childView removeFromSuperview];
    }

    void setLabelText(void* label, void* text) override {
        if (label == nullptr || ![(__bridge id)label isKindOfClass:NSTextField.class]) return;
        ((__bridge NSTextField*)label).stringValue = text == nullptr ? @"" : (__bridge NSString*)text;
    }

    void setLabelTextUTF8(void* label, std::string_view text) override {
        if (label == nullptr || ![(__bridge id)label isKindOfClass:NSTextField.class]) return;
        ((__bridge NSTextField*)label).stringValue = stringFromUTF8(text);
    }

    void setLabelAlignment(void* label, uint64_t alignment) override {
        if (label != nullptr && [(__bridge id)label isKindOfClass:NSTextField.class]) {
            ((__bridge NSTextField*)label).alignment = static_cast<NSTextAlignment>(alignment);
        }
    }

    void setLabelTextRGBA(void* label, double red, double green, double blue,
                          double alpha) override {
        if (label == nullptr || ![(__bridge id)label isKindOfClass:NSTextField.class]) return;
        ((__bridge NSTextField*)label).textColor =
            [NSColor colorWithSRGBRed:std::clamp(red, 0.0, 1.0)
                                green:std::clamp(green, 0.0, 1.0)
                                 blue:std::clamp(blue, 0.0, 1.0)
                                alpha:std::clamp(alpha, 0.0, 1.0)];
    }

    NSView* presentationView(void* object) {
        if (object == nullptr) return nil;
        id native = (__bridge id)object;
        if ([native isKindOfClass:NSWindow.class])
            return [(NSWindow*)native contentView];
        return [native isKindOfClass:NSView.class] ? (NSView*)native : nil;
    }

    void setViewImageData(void* view, const void* bytes, size_t length) override {
        if (view == nullptr || bytes == nullptr || length == 0) return;
        NSData* data = [NSData dataWithBytes:bytes length:length];
        NSImage* image = [[NSImage alloc] initWithData:data];
        if (image == nil) return;
        NSView* nativeView = presentationView(view);
        if (nativeView == nil) return;
        nativeView.wantsLayer = YES;
        NSRect proposed = NSMakeRect(0, 0, std::max(1.0, nativeView.bounds.size.width),
                                     std::max(1.0, nativeView.bounds.size.height));
        CGImageRef cgImage = [image CGImageForProposedRect:&proposed context:nil hints:nil];
        if (cgImage != nullptr) {
            nativeView.layer.contents = (__bridge id)cgImage;
            nativeView.layer.masksToBounds = YES;
            [nativeView setNeedsDisplay:YES];
        }
    }

    void setViewBitmap(void* view, const void* bytes, size_t length, uint32_t width,
                       uint32_t height, uint32_t bytesPerRow, uint32_t format) override {
        NSView* nativeView = presentationView(view);
        if (nativeView == nil || bytes == nullptr || width == 0 || height == 0 || bytesPerRow == 0)
            return;
        const uint64_t required = static_cast<uint64_t>(bytesPerRow) * height;
        if (required > length || required > SIZE_MAX ||
            (format != MOSAIC_UIKIT_PIXEL_FORMAT_XRGB1555_LE &&
             format != MOSAIC_UIKIT_PIXEL_FORMAT_RGBA8888))
            return;
        if (format == MOSAIC_UIKIT_PIXEL_FORMAT_RGBA8888 && bytesPerRow < width * 4U)
            return;
        CFDataRef data = CFDataCreate(kCFAllocatorDefault, static_cast<const UInt8*>(bytes),
                                      static_cast<CFIndex>(required));
        if (data == nullptr) return;
        CGDataProviderRef provider = CGDataProviderCreateWithCFData(data);
        CGColorSpaceRef colorSpace = CGColorSpaceCreateDeviceRGB();
        CGImageRef image = nullptr;
        if (provider != nullptr && colorSpace != nullptr) {
            const bool rgba = format == MOSAIC_UIKIT_PIXEL_FORMAT_RGBA8888;
            const CGBitmapInfo info = rgba
                ? static_cast<CGBitmapInfo>(static_cast<uint32_t>(kCGImageAlphaLast) |
                                            static_cast<uint32_t>(kCGBitmapByteOrder32Big))
                : static_cast<CGBitmapInfo>(
                      static_cast<uint32_t>(kCGImageAlphaNoneSkipFirst) |
                      static_cast<uint32_t>(kCGBitmapByteOrder16Little));
            image = CGImageCreate(width, height, rgba ? 8U : 5U, rgba ? 32U : 16U,
                                  bytesPerRow, colorSpace, info, provider, nullptr, false,
                                  kCGRenderingIntentDefault);
        }
        if (const char* trace = std::getenv("MOSAIC_UIKIT_TRACE");
            trace != nullptr && trace[0] != '\0' && trace[0] != '0') {
            std::fprintf(stderr,
                         "[uikit-presenter] bitmap view=%p native=%p %ux%u row=%u len=%zu format=%u image=%p\n",
                         view, (__bridge void*)nativeView, width, height, bytesPerRow, length,
                         format, (void*)image);
        }
        if (image != nullptr) {
            nativeView.wantsLayer = YES;
            nativeView.layer.contents = (__bridge id)image;
            nativeView.layer.contentsGravity = @"resize";
            nativeView.layer.masksToBounds = YES;
            [nativeView setNeedsDisplay:YES];
            CGImageRelease(image);
        }
        if (colorSpace != nullptr) CGColorSpaceRelease(colorSpace);
        if (provider != nullptr) CGDataProviderRelease(provider);
        CFRelease(data);
    }

    void setViewAlpha(void* view, double alpha) override {
        NSView* nativeView = presentationView(view);
        if (nativeView == nil) return;
        nativeView.alphaValue = std::clamp(alpha, 0.0, 1.0);
    }

    void setViewBackgroundRGBA(void* view, double red, double green, double blue,
                               double alpha) override {
        NSView* nativeView = presentationView(view);
        if (nativeView == nil) return;
        nativeView.wantsLayer = YES;
        NSColor* color = [NSColor colorWithSRGBRed:std::clamp(red, 0.0, 1.0)
                                              green:std::clamp(green, 0.0, 1.0)
                                               blue:std::clamp(blue, 0.0, 1.0)
                                              alpha:std::clamp(alpha, 0.0, 1.0)];
        nativeView.layer.backgroundColor = color.CGColor;
    }

    void setTitle(void* window, void* title) override {
        if (window != nullptr && title != nullptr) {
            ((__bridge NSWindow*)window).title = (__bridge NSString*)title;
        }
    }

    void setTitleUTF8(void* window, std::string_view title) override {
        if (window != nullptr) ((__bridge NSWindow*)window).title = stringFromUTF8(title);
    }

    void present(void* window) override {
        if (window == nullptr) return;
        NSWindow* nativeWindow = (__bridge NSWindow*)window;
        NSApplication* app = NSApplication.sharedApplication;
        [app activateIgnoringOtherApps:YES];
        [nativeWindow makeKeyAndOrderFront:nil];
        [nativeWindow orderFrontRegardless];
        [nativeWindow displayIfNeeded];
        [app updateWindows];
        if (presented_.insert(window).second) ++presentedWindowCount_;
    }

    void hide(void* window) override {
        if (window != nullptr) [(__bridge NSWindow*)window orderOut:nil];
    }

    void minimize(void* window) override {
        if (window != nullptr) [(__bridge NSWindow*)window miniaturize:nil];
    }

    void restore(void* window) override {
        if (window == nullptr) return;
        [(__bridge NSWindow*)window deminiaturize:nil];
        [(__bridge NSWindow*)window makeKeyAndOrderFront:nil];
    }

    void setZoomed(void* window, bool zoomed) override {
        if (window == nullptr) return;
        NSWindow* nativeWindow = (__bridge NSWindow*)window;
        if (nativeWindow.zoomed != zoomed) [nativeWindow zoom:nil];
    }

    void setFullScreen(void* window, bool fullScreen) override {
        if (window == nullptr) return;
        NSWindow* nativeWindow = (__bridge NSWindow*)window;
        const bool current = (nativeWindow.styleMask & NSWindowStyleMaskFullScreen) != 0;
        if (current != fullScreen) [nativeWindow toggleFullScreen:nil];
    }

    void pumpEvents() override {
        if (!applicationReady_) return;
        NSApplication* app = NSApplication.sharedApplication;
        @autoreleasepool {
            // Drain only events already queued. Never block guest execution at
            // a cooperative runtime boundary. A hard cap prevents a hostile or
            // noisy host event source from starving the guest indefinitely.
            constexpr size_t kMaximumEventsPerPump = 64U;
            for (size_t index = 0; index < kMaximumEventsPerPump; ++index) {
                NSEvent* event = [app nextEventMatchingMask:NSEventMaskAny
                                                  untilDate:[NSDate distantPast]
                                                     inMode:NSDefaultRunLoopMode
                                                    dequeue:YES];
                if (event == nil) break;
                [app sendEvent:event];
            }
            [app updateWindows];
        }
    }

    void runEventLoop() override {
        NSApplication* app = NSApplication.sharedApplication;
        while (hasVisibleWindow()) {
            @autoreleasepool {
                NSEvent* event = [app nextEventMatchingMask:NSEventMaskAny
                                                  untilDate:[NSDate dateWithTimeIntervalSinceNow:0.05]
                                                     inMode:NSDefaultRunLoopMode
                                                    dequeue:YES];
                if (event != nil) [app sendEvent:event];
                [app updateWindows];
            }
        }
    }

    void setHostScene(void*) override {}
    PlatformWindowBackend backend() const override { return PlatformWindowBackend::Cocoa; }
    size_t presentedWindowCount() const override { return presentedWindowCount_; }
    size_t attachedViewCount() const override { return attachedViewCount_; }

private:
    void* retainObject(id object) {
        void* retained = (__bridge_retained void*)object;
        retainedObjects_.push_back(retained);
        return retained;
    }

    bool hasVisibleWindow() const {
        for (void* value : presented_) {
            if ([(__bridge NSWindow*)value isVisible]) return true;
        }
        return false;
    }

    std::vector<void*> retainedObjects_;
    std::vector<void*> retainedProxies_;
    std::unordered_set<void*> presented_;
    bool applicationReady_ = false;
    size_t presentedWindowCount_ = 0;
    size_t attachedViewCount_ = 0;
};

}  // namespace

PlatformWindowPresenter& platformWindowPresenter() {
    static CocoaWindowPresenter presenter;
    return presenter;
}

}  // namespace mosaic::appkit::detail

#endif
