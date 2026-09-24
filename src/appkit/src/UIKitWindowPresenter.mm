#include <TargetConditionals.h>

#if TARGET_OS_IOS

#import <UIKit/UIKit.h>
#import <objc/message.h>

#include <vector>

#include "PlatformWindowPresenter.h"

@interface MosaicUIKitButtonProxy : NSObject
@property(nonatomic, unsafe_unretained) id guestButton;
- (void)activate:(id)sender;
@end

@implementation MosaicUIKitButtonProxy
- (void)activate:(id)sender {
    if (self.guestButton != nil) {
        reinterpret_cast<void (*)(id, SEL, id)>(objc_msgSend)(
            self.guestButton, sel_registerName("performClick:"), sender);
    }
}
@end

namespace mosaic::appkit::detail {

namespace {

constexpr NSInteger kGuestTitleTag = 0x4D4F5341;
constexpr NSInteger kGuestContentTag = 0x4D4F5342;

UIWindowScene* activeWindowScene() {
    UIWindowScene* fallback = nil;
    for (UIScene* scene in UIApplication.sharedApplication.connectedScenes) {
        if (![scene isKindOfClass:UIWindowScene.class]) {
            continue;
        }
        auto* windowScene = static_cast<UIWindowScene*>(scene);
        if (scene.activationState == UISceneActivationStateForegroundActive) {
            return windowScene;
        }
        if (fallback == nil) {
            fallback = windowScene;
        }
    }
    return fallback;
}

UILabel* makeLabel(NSString* text, UIFont* font, UIColor* color) {
    UILabel* label = [[UILabel alloc] initWithFrame:CGRectZero];
    label.translatesAutoresizingMaskIntoConstraints = NO;
    label.text = text;
    label.font = font;
    label.textColor = color;
    label.numberOfLines = 0;
    return label;
}

UIViewController* makeRootViewController(const WindowRect& contentRect) {
    UIViewController* controller = [[UIViewController alloc] init];
    controller.view.backgroundColor = UIColor.systemBackgroundColor;

    UIView* mark = [[UIView alloc] initWithFrame:CGRectZero];
    mark.translatesAutoresizingMaskIntoConstraints = NO;
    mark.backgroundColor = UIColor.systemIndigoColor;
    mark.layer.cornerRadius = 18;

    UILabel* monogram = makeLabel(@"M", [UIFont systemFontOfSize:28 weight:UIFontWeightBold],
                                  UIColor.whiteColor);
    monogram.textAlignment = NSTextAlignmentCenter;
    [mark addSubview:monogram];

    UILabel* title = makeLabel(@"macOS guest", [UIFont preferredFontForTextStyle:UIFontTextStyleLargeTitle],
                               UIColor.labelColor);
    title.tag = kGuestTitleTag;
    title.adjustsFontForContentSizeCategory = YES;

    UILabel* subtitle = makeLabel(
        @"Mosaic is presenting this NSWindow through native UIKit.",
        [UIFont preferredFontForTextStyle:UIFontTextStyleBody], UIColor.secondaryLabelColor);
    subtitle.adjustsFontForContentSizeCategory = YES;

    UILabel* status = makeLabel(@"●  Compatibility surface active",
                                [UIFont preferredFontForTextStyle:UIFontTextStyleFootnote],
                                UIColor.systemGreenColor);
    status.adjustsFontForContentSizeCategory = YES;

    UILabel* geometry = makeLabel(
        [NSString stringWithFormat:@"Guest content: %.0f × %.0f pt", contentRect.width,
                                   contentRect.height],
        [UIFont monospacedSystemFontOfSize:13 weight:UIFontWeightRegular],
        UIColor.tertiaryLabelColor);

    UIView* guestContent = [[UIView alloc] initWithFrame:CGRectZero];
    guestContent.translatesAutoresizingMaskIntoConstraints = NO;
    guestContent.tag = kGuestContentTag;
    guestContent.backgroundColor = UIColor.secondarySystemBackgroundColor;
    guestContent.layer.cornerRadius = 18;
    guestContent.clipsToBounds = YES;

    UIStackView* stack = [[UIStackView alloc]
        initWithArrangedSubviews:@[mark, title, subtitle, status, geometry, guestContent]];
    stack.translatesAutoresizingMaskIntoConstraints = NO;
    stack.axis = UILayoutConstraintAxisVertical;
    stack.spacing = 18;
    stack.alignment = UIStackViewAlignmentLeading;
    [controller.view addSubview:stack];

    UILayoutGuide* safeArea = controller.view.safeAreaLayoutGuide;
    [NSLayoutConstraint activateConstraints:@[
        [mark.widthAnchor constraintEqualToConstant:64],
        [mark.heightAnchor constraintEqualToConstant:64],
        [monogram.leadingAnchor constraintEqualToAnchor:mark.leadingAnchor],
        [monogram.trailingAnchor constraintEqualToAnchor:mark.trailingAnchor],
        [monogram.topAnchor constraintEqualToAnchor:mark.topAnchor],
        [monogram.bottomAnchor constraintEqualToAnchor:mark.bottomAnchor],
        [stack.leadingAnchor constraintEqualToAnchor:safeArea.leadingAnchor constant:28],
        [stack.trailingAnchor constraintLessThanOrEqualToAnchor:safeArea.trailingAnchor constant:-28],
        [stack.centerYAnchor constraintEqualToAnchor:safeArea.centerYAnchor],
        [guestContent.widthAnchor constraintEqualToAnchor:stack.widthAnchor],
        [guestContent.heightAnchor constraintEqualToConstant:140],
    ]];
    return controller;
}

class UIKitWindowPresenter final : public PlatformWindowPresenter {
public:
    ~UIKitWindowPresenter() override {
        for (void* window : windows_) {
            CFRelease(window);
        }
        for (void* view : retainedViews_) {
            CFRelease(view);
        }
        for (void* proxy : retainedActionProxies_) {
            CFRelease(proxy);
        }
    }

    void* createWindow(const WindowRect& contentRect) override {
        UIWindowScene* scene = hostScene_ != nullptr
                                   ? (__bridge UIWindowScene*)hostScene_
                                   : activeWindowScene();
        if (scene == nil) {
            return nullptr;
        }
        UIWindow* window = [[UIWindow alloc] initWithWindowScene:scene];
        window.rootViewController = makeRootViewController(contentRect);
        window.rootViewController.view.frame = scene.coordinateSpace.bounds;
        [window.rootViewController.view layoutIfNeeded];
        void* retainedWindow = (__bridge_retained void*)window;
        windows_.push_back(retainedWindow);
        return retainedWindow;
    }

    void* windowContentView(void* window) override {
        if (window == nullptr) {
            return nullptr;
        }
        UIWindow* nativeWindow = (__bridge UIWindow*)window;
        return (__bridge void*)[nativeWindow.rootViewController.view
            viewWithTag:kGuestContentTag];
    }

    void* createView(const WindowRect& frame) override {
        UIView* view = [[UIView alloc] initWithFrame:rect(frame)];
        return retainView(view);
    }

    void* createLabel(void* text) override {
        NSString* string = text == nullptr ? @"" : (__bridge NSString*)text;
        UILabel* label = makeLabel(string,
                                   [UIFont preferredFontForTextStyle:UIFontTextStyleHeadline],
                                   UIColor.labelColor);
        label.translatesAutoresizingMaskIntoConstraints = YES;
        return retainView(label);
    }

    void* createButton(void* title, void* guestButton) override {
        UIButton* button = [UIButton buttonWithType:UIButtonTypeSystem];
        UIButtonConfiguration* configuration =
            [UIButtonConfiguration filledButtonConfiguration];
        configuration.title = title == nullptr ? @"" : (__bridge NSString*)title;
        configuration.cornerStyle = UIButtonConfigurationCornerStyleMedium;
        button.configuration = configuration;
        MosaicUIKitButtonProxy* proxy = [[MosaicUIKitButtonProxy alloc] init];
        proxy.guestButton = (__bridge id)guestButton;
        [button addTarget:proxy action:@selector(activate:)
         forControlEvents:UIControlEventPrimaryActionTriggered];
        retainedActionProxies_.push_back((__bridge_retained void*)proxy);
        return retainView(button);
    }

    void setViewFrame(void* view, const WindowRect& frame) override {
        if (view != nullptr) {
            [(__bridge UIView*)view setFrame:rect(frame)];
        }
    }

    void addSubview(void* parent, void* child) override {
        placeSubview(parent, child, nullptr, 0, PlatformSubviewPlacement::Front);
    }

    void placeSubview(void* parent, void* child, void* relativeTo, size_t index,
                      PlatformSubviewPlacement placement) override {
        if (parent == nullptr || child == nullptr) return;
        UIView* parentView = (__bridge UIView*)parent;
        UIView* childView = (__bridge UIView*)child;
        const bool newlyAttached = childView.superview == nil;
        if (childView.superview != parentView) {
            CGRect frame = childView.frame;
            const CGFloat parentWidth = CGRectGetWidth(parentView.bounds);
            if (parentWidth > 32 && CGRectGetMaxX(frame) > parentWidth - 16) {
                frame.origin.x = 16;
                frame.size.width = parentWidth - 32;
            }
            if (CGRectGetHeight(parentView.bounds) > 0) {
                frame.origin.y = CGRectGetHeight(parentView.bounds) - CGRectGetMaxY(frame);
                childView.frame = frame;
            }
            childView.autoresizingMask = UIViewAutoresizingFlexibleWidth |
                                         UIViewAutoresizingFlexibleTopMargin |
                                         UIViewAutoresizingFlexibleBottomMargin;
        }
        UIView* relative = relativeTo == nullptr ? nil : (__bridge UIView*)relativeTo;
        if (relative != nil && relative.superview != parentView) relative = nil;
        switch (placement) {
            case PlatformSubviewPlacement::Above:
                relative != nil ? [parentView insertSubview:childView aboveSubview:relative]
                                : [parentView addSubview:childView];
                break;
            case PlatformSubviewPlacement::Below:
                relative != nil ? [parentView insertSubview:childView belowSubview:relative]
                                : [parentView insertSubview:childView atIndex:0];
                break;
            case PlatformSubviewPlacement::Back:
                [parentView insertSubview:childView atIndex:0];
                break;
            case PlatformSubviewPlacement::AtIndex:
                [parentView insertSubview:childView
                                  atIndex:MIN(index, parentView.subviews.count)];
                break;
            case PlatformSubviewPlacement::Front:
                [parentView addSubview:childView];
                break;
        }
        if (newlyAttached) ++attachedViewCount_;
    }

    void removeFromSuperview(void* child) override {
        if (child == nullptr) return;
        UIView* childView = (__bridge UIView*)child;
        if (childView.superview != nil && attachedViewCount_ != 0) --attachedViewCount_;
        [childView removeFromSuperview];
    }

    void setLabelText(void* label, void* text) override {
        if (label != nullptr && [(__bridge id)label isKindOfClass:UILabel.class]) {
            ((__bridge UILabel*)label).text = text == nullptr ? @"" : (__bridge NSString*)text;
        }
    }

    void setLabelAlignment(void* label, uint64_t alignment) override {
        if (label != nullptr && [(__bridge id)label isKindOfClass:UILabel.class]) {
            ((__bridge UILabel*)label).textAlignment =
                static_cast<NSTextAlignment>(alignment);
        }
    }

    void setLabelTextRGBA(void* label, double red, double green, double blue,
                          double alpha) override {
        if (label == nullptr || ![(__bridge id)label isKindOfClass:UILabel.class]) return;
        ((__bridge UILabel*)label).textColor =
            [UIColor colorWithRed:std::clamp(red, 0.0, 1.0)
                            green:std::clamp(green, 0.0, 1.0)
                             blue:std::clamp(blue, 0.0, 1.0)
                            alpha:std::clamp(alpha, 0.0, 1.0)];
    }

    void setTitle(void* window, void* title) override {
        if (window == nullptr || title == nullptr) {
            return;
        }
        auto* nativeWindow = (__bridge UIWindow*)window;
        UILabel* label = [nativeWindow.rootViewController.view viewWithTag:kGuestTitleTag];
        if ([(__bridge id)title isKindOfClass:NSString.class]) {
            label.text = (__bridge NSString*)title;
        }
    }

    void present(void* window) override {
        if (window == nullptr) {
            return;
        }
        [(__bridge UIWindow*)window makeKeyAndVisible];
        ++presentedWindowCount_;
    }

    void setHostScene(void* scene) override {
        id candidate = (__bridge id)scene;
        hostScene_ = [candidate isKindOfClass:UIWindowScene.class] ? scene : nullptr;
    }

    PlatformWindowBackend backend() const override {
        return PlatformWindowBackend::UIKit;
    }

    size_t presentedWindowCount() const override {
        return presentedWindowCount_;
    }

    size_t attachedViewCount() const override {
        return attachedViewCount_;
    }

private:
    static CGRect rect(const WindowRect& frame) {
        return CGRectMake(frame.x, frame.y, frame.width, frame.height);
    }

    void* retainView(UIView* view) {
        void* retainedView = (__bridge_retained void*)view;
        retainedViews_.push_back(retainedView);
        return retainedView;
    }

    void* hostScene_ = nullptr;
    std::vector<void*> windows_;
    std::vector<void*> retainedViews_;
    std::vector<void*> retainedActionProxies_;
    size_t presentedWindowCount_ = 0;
    size_t attachedViewCount_ = 0;
};

}  // namespace

PlatformWindowPresenter& platformWindowPresenter() {
    static UIKitWindowPresenter presenter;
    return presenter;
}

}  // namespace mosaic::appkit::detail

#endif
