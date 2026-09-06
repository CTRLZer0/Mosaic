/*
 * Mosaic — live UIKit relocalization support.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#import "MosaicLocalizationUI.h"

#import <UIKit/UIKit.h>

#import "MosaicLocalization.h"

static NSString* MOSAICReplacement(NSString* text, NSDictionary<NSString*, NSString*>* replacements) {
    if (text.length == 0) return text;
    return replacements[text] ?: text;
}

static void MOSAICRelocalizeAccessibility(id object, NSDictionary<NSString*, NSString*>* replacements) {
    if (![object isKindOfClass:UIView.class]) return;
    UIView* view = object;
    view.accessibilityLabel = MOSAICReplacement(view.accessibilityLabel, replacements);
    view.accessibilityHint = MOSAICReplacement(view.accessibilityHint, replacements);
    view.accessibilityValue = MOSAICReplacement(view.accessibilityValue, replacements);
}

static void MOSAICRelocalizeAttributedText(id object, SEL getter, SEL setter,
                                           NSDictionary<NSString*, NSString*>* replacements) {
    if (![object respondsToSelector:getter] || ![object respondsToSelector:setter]) return;
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Warc-performSelector-leaks"
    NSAttributedString* value = [object performSelector:getter];
#pragma clang diagnostic pop
    if (![value isKindOfClass:NSAttributedString.class]) return;
    NSString* replacement = replacements[value.string];
    if (replacement.length == 0) return;
    NSMutableAttributedString* updated = [value mutableCopy];
    [updated replaceCharactersInRange:NSMakeRange(0, updated.length) withString:replacement];
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Warc-performSelector-leaks"
    [object performSelector:setter withObject:updated];
#pragma clang diagnostic pop
}
static void MOSAICRelocalizeView(UIView* view, NSDictionary<NSString*, NSString*>* replacements) {
    if (view == nil) return;
    MOSAICRelocalizeAccessibility(view, replacements);
    if ([view isKindOfClass:UILabel.class]) {
        UILabel* label = (UILabel*)view;
        label.text = MOSAICReplacement(label.text, replacements);
        MOSAICRelocalizeAttributedText(label, @selector(attributedText), @selector(setAttributedText:), replacements);
    } else if ([view isKindOfClass:UIButton.class]) {
        UIButton* button = (UIButton*)view;
        for (NSNumber* stateValue in @[@(UIControlStateNormal), @(UIControlStateHighlighted),
                                       @(UIControlStateSelected), @(UIControlStateDisabled)]) {
            UIControlState state = (UIControlState)stateValue.unsignedIntegerValue;
            NSString* title = [button titleForState:state];
            NSString* replacement = replacements[title];
            if (replacement != nil) [button setTitle:replacement forState:state];
        }
        if (button.configuration != nil) {
            UIButtonConfiguration* configuration = [button.configuration copy];
            configuration.title = MOSAICReplacement(configuration.title, replacements);
            configuration.subtitle = MOSAICReplacement(configuration.subtitle, replacements);
            button.configuration = configuration;
        }
    } else if ([view isKindOfClass:UITextField.class]) {
        UITextField* field = (UITextField*)view;
        field.placeholder = MOSAICReplacement(field.placeholder, replacements);
    } else if ([view isKindOfClass:UITextView.class]) {
        UITextView* textView = (UITextView*)view;
        if (!textView.editable) textView.text = MOSAICReplacement(textView.text, replacements);
    } else if ([view isKindOfClass:UISearchBar.class]) {
        UISearchBar* searchBar = (UISearchBar*)view;
        searchBar.placeholder = MOSAICReplacement(searchBar.placeholder, replacements);
    } else if ([view isKindOfClass:UISegmentedControl.class]) {
        UISegmentedControl* segmented = (UISegmentedControl*)view;
        for (NSInteger index = 0; index < segmented.numberOfSegments; ++index) {
            NSString* title = [segmented titleForSegmentAtIndex:index];
            NSString* replacement = replacements[title];
            if (replacement != nil) [segmented setTitle:replacement forSegmentAtIndex:index];
        }
    }
    for (UIView* child in view.subviews) MOSAICRelocalizeView(child, replacements);
}
static void MOSAICRelocalizeBarButtonItem(UIBarButtonItem* item,
                                          NSDictionary<NSString*, NSString*>* replacements) {
    item.title = MOSAICReplacement(item.title, replacements);
    item.accessibilityLabel = MOSAICReplacement(item.accessibilityLabel, replacements);
    item.accessibilityHint = MOSAICReplacement(item.accessibilityHint, replacements);
}

static void MOSAICRelocalizeController(UIViewController* controller,
                                       NSDictionary<NSString*, NSString*>* replacements,
                                       NSHashTable<UIViewController*>* visited) {
    if (controller == nil || [visited containsObject:controller]) return;
    [visited addObject:controller];
    controller.title = MOSAICReplacement(controller.title, replacements);
    UINavigationItem* navigationItem = controller.navigationItem;
    navigationItem.title = MOSAICReplacement(navigationItem.title, replacements);
    navigationItem.prompt = MOSAICReplacement(navigationItem.prompt, replacements);
    navigationItem.backButtonTitle = MOSAICReplacement(navigationItem.backButtonTitle, replacements);
    if (controller.tabBarItem != nil)
        controller.tabBarItem.title = MOSAICReplacement(controller.tabBarItem.title, replacements);
    for (UIBarButtonItem* item in navigationItem.leftBarButtonItems ?: @[])
        MOSAICRelocalizeBarButtonItem(item, replacements);
    for (UIBarButtonItem* item in navigationItem.rightBarButtonItems ?: @[])
        MOSAICRelocalizeBarButtonItem(item, replacements);
    if (controller.isViewLoaded) MOSAICRelocalizeView(controller.view, replacements);
    for (UIViewController* child in controller.childViewControllers)
        MOSAICRelocalizeController(child, replacements, visited);
    MOSAICRelocalizeController(controller.presentedViewController, replacements, visited);
}

@interface MOSAICLiveLocalizationRefreshObserver : NSObject
@property(nonatomic, copy) NSString* lastLanguageCode;
@end

@implementation MOSAICLiveLocalizationRefreshObserver
- (instancetype)init {
    self = [super init];
    if (self) _lastLanguageCode = [MOSAICCurrentLanguageCode() copy];
    return self;
}
- (void)languageDidChange:(NSNotification*)notification {
    NSString* previous = notification.userInfo[MOSAICLanguagePreviousCodeUserInfoKey];
    if (previous.length == 0) previous = self.lastLanguageCode;
    NSString* current = notification.userInfo[MOSAICLanguageCurrentCodeUserInfoKey];
    if (current.length == 0) current = MOSAICCurrentLanguageCode();
    self.lastLanguageCode = current ?: @"";
    NSDictionary<NSString*, NSString*>* replacements =
        MOSAICLocalizationReplacementMap(previous ?: @"", current ?: @"");
    if (replacements.count == 0) return;
    dispatch_async(dispatch_get_main_queue(), ^{
        NSHashTable<UIViewController*>* visited = [NSHashTable weakObjectsHashTable];
        for (UIScene* scene in UIApplication.sharedApplication.connectedScenes) {
            if (![scene isKindOfClass:UIWindowScene.class]) continue;
            for (UIWindow* window in ((UIWindowScene*)scene).windows) {
                MOSAICRelocalizeController(window.rootViewController, replacements, visited);
                MOSAICRelocalizeView(window, replacements);
            }
        }
    });
}
@end
void MOSAICInstallLiveLocalizationRefresh(void) {
    static MOSAICLiveLocalizationRefreshObserver* observer;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        observer = [[MOSAICLiveLocalizationRefreshObserver alloc] init];
        [NSNotificationCenter.defaultCenter addObserver:observer
                                               selector:@selector(languageDidChange:)
                                                   name:MOSAICLanguageDidChangeNotification
                                                 object:nil];
    });
}
