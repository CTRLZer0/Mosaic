#include <TargetConditionals.h>

#if TARGET_OS_IOS

#import <UIKit/UIKit.h>

#include <vector>

#include "PlatformWindowPresenter.h"

namespace mosaic::appkit::detail {

namespace {

constexpr NSInteger kGuestTitleTag = 0x4D4F5341;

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

    UIStackView* stack = [[UIStackView alloc] initWithArrangedSubviews:@[mark, title, subtitle, status, geometry]];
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
    ]];
    return controller;
}

class UIKitWindowPresenter final : public PlatformWindowPresenter {
public:
    ~UIKitWindowPresenter() override {
        for (void* window : windows_) {
            CFRelease(window);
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
        void* retainedWindow = (__bridge_retained void*)window;
        windows_.push_back(retainedWindow);
        return retainedWindow;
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

private:
    void* hostScene_ = nullptr;
    std::vector<void*> windows_;
    size_t presentedWindowCount_ = 0;
};

}  // namespace

PlatformWindowPresenter& platformWindowPresenter() {
    static UIKitWindowPresenter presenter;
    return presenter;
}

}  // namespace mosaic::appkit::detail

#endif
