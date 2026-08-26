#import <Foundation/Foundation.h>
#import <CoreGraphics/CoreGraphics.h>
#import <objc/message.h>

#include <stdio.h>

@protocol NSApplicationDelegate <NSObject>
@optional
- (void)applicationDidFinishLaunching:(NSNotification*)notification;
@end

typedef NSUInteger NSWindowStyleMask;
typedef NSUInteger NSBackingStoreType;
typedef NSUInteger NSEventType;

@class NSApplication;
NSApplication* NSApp = nil;
const CGPoint NSZeroPoint = {0.0, 0.0};

static NSMutableDictionary* MosaicWindowState;
static NSMutableArray<NSDictionary*>* MosaicViews;

static void MosaicPublishUI(void) {
    if (MosaicWindowState == nil) {
        return;
    }
    NSMutableDictionary* state = [MosaicWindowState mutableCopy];
    state[@"views"] = MosaicViews ?: @[];
    NSError* error = nil;
    NSData* data = [NSJSONSerialization dataWithJSONObject:state options:0 error:&error];
    if (data == nil || error != nil) {
        return;
    }
    NSString* json = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
    fprintf(stdout, "__MOSAIC_UI__%s\n", json.UTF8String);
    fflush(stdout);
}

@interface NSView : NSObject
@property(nonatomic, assign) CGRect frame;
- (instancetype)initWithFrame:(CGRect)frame;
- (void)addSubview:(NSView*)view;
- (NSDictionary*)mosaicDescription;
@end

@implementation NSView
- (instancetype)initWithFrame:(CGRect)frame {
    self = [super init];
    if (self) {
        _frame = frame;
    }
    return self;
}

- (NSDictionary*)mosaicDescription {
    return @{
        @"type": @"view",
        @"x": @(self.frame.origin.x),
        @"y": @(self.frame.origin.y),
        @"width": @(self.frame.size.width),
        @"height": @(self.frame.size.height),
    };
}

- (void)addSubview:(NSView*)view {
    if (view == nil) {
        return;
    }
    if (MosaicViews == nil) {
        MosaicViews = [NSMutableArray array];
    }
    [MosaicViews addObject:[view mosaicDescription]];
    MosaicPublishUI();
}
@end

@interface NSTextField : NSView
@property(nonatomic, copy) NSString* stringValue;
@property(nonatomic, assign) NSUInteger alignment;
+ (instancetype)labelWithString:(NSString*)string;
@end

@implementation NSTextField
+ (instancetype)labelWithString:(NSString*)string {
    NSTextField* field = [[self alloc] initWithFrame:CGRectZero];
    field.stringValue = string;
    return field;
}

- (NSDictionary*)mosaicDescription {
    return @{
        @"type": @"label",
        @"text": self.stringValue ?: @"",
        @"alignment": @(self.alignment),
        @"x": @(self.frame.origin.x),
        @"y": @(self.frame.origin.y),
        @"width": @(self.frame.size.width),
        @"height": @(self.frame.size.height),
    };
}
@end

@interface NSButton : NSView
@property(nonatomic, copy) NSString* title;
@property(nonatomic, strong) id target;
@property(nonatomic, assign) SEL action;
+ (instancetype)buttonWithTitle:(NSString*)title target:(id)target action:(SEL)action;
- (void)performClick:(id)sender;
@end

@implementation NSButton
+ (instancetype)buttonWithTitle:(NSString*)title target:(id)target action:(SEL)action {
    NSButton* button = [[self alloc] initWithFrame:CGRectZero];
    button.title = title;
    button.target = target;
    button.action = action;
    return button;
}

- (NSDictionary*)mosaicDescription {
    return @{
        @"type": @"button",
        @"text": self.title ?: @"",
        @"x": @(self.frame.origin.x),
        @"y": @(self.frame.origin.y),
        @"width": @(self.frame.size.width),
        @"height": @(self.frame.size.height),
    };
}

- (void)performClick:(id)sender {
    if (self.target != nil && self.action != NULL &&
        [self.target respondsToSelector:self.action]) {
        ((void (*)(id, SEL, id))objc_msgSend)(self.target, self.action, self);
    }
}
@end

@interface NSWindow : NSObject
@property(nonatomic, copy) NSString* title;
@property(nonatomic, strong) NSView* contentView;
@property(nonatomic, assign) CGRect contentRect;
- (instancetype)initWithContentRect:(CGRect)contentRect
                          styleMask:(NSWindowStyleMask)styleMask
                            backing:(NSBackingStoreType)backingStoreType
                              defer:(BOOL)deferred;
- (void)center;
- (void)makeKeyAndOrderFront:(id)sender;
- (void)orderOut:(id)sender;
@end

@implementation NSWindow
- (instancetype)initWithContentRect:(CGRect)contentRect
                          styleMask:(NSWindowStyleMask)styleMask
                            backing:(NSBackingStoreType)backingStoreType
                              defer:(BOOL)deferred {
    (void)styleMask;
    (void)backingStoreType;
    (void)deferred;
    self = [super init];
    if (self) {
        _contentRect = contentRect;
        _contentView = [[NSView alloc] initWithFrame:contentRect];
        MosaicViews = [NSMutableArray array];
        MosaicWindowState = [@{
            @"visible": @NO,
            @"title": @"macOS guest",
            @"width": @(contentRect.size.width),
            @"height": @(contentRect.size.height),
        } mutableCopy];
    }
    return self;
}

- (void)setTitle:(NSString*)title {
    _title = [title copy];
    MosaicWindowState[@"title"] = _title ?: @"macOS guest";
    MosaicPublishUI();
}

- (void)center {}

- (void)makeKeyAndOrderFront:(id)sender {
    (void)sender;
    MosaicWindowState[@"visible"] = @YES;
    MosaicPublishUI();
}

- (void)orderOut:(id)sender {
    (void)sender;
    MosaicWindowState[@"visible"] = @NO;
    MosaicPublishUI();
}
@end

@interface NSEvent : NSObject
+ (instancetype)otherEventWithType:(NSEventType)type
                           location:(CGPoint)location
                      modifierFlags:(NSUInteger)modifierFlags
                          timestamp:(NSTimeInterval)timestamp
                       windowNumber:(NSInteger)windowNumber
                            context:(id)context
                            subtype:(short)subtype
                              data1:(NSInteger)data1
                              data2:(NSInteger)data2;
@end

@implementation NSEvent
+ (instancetype)otherEventWithType:(NSEventType)type
                           location:(CGPoint)location
                      modifierFlags:(NSUInteger)modifierFlags
                          timestamp:(NSTimeInterval)timestamp
                       windowNumber:(NSInteger)windowNumber
                            context:(id)context
                            subtype:(short)subtype
                              data1:(NSInteger)data1
                              data2:(NSInteger)data2 {
    (void)type;
    (void)location;
    (void)modifierFlags;
    (void)timestamp;
    (void)windowNumber;
    (void)context;
    (void)subtype;
    (void)data1;
    (void)data2;
    return [[self alloc] init];
}
@end

@interface NSApplication : NSObject
@property(nonatomic, strong) id<NSApplicationDelegate> delegate;
+ (instancetype)sharedApplication;
- (void)run;
- (void)stop:(id)sender;
- (void)postEvent:(NSEvent*)event atStart:(BOOL)atStart;
- (void)activateIgnoringOtherApps:(BOOL)flag;
@end

@implementation NSApplication
+ (instancetype)sharedApplication {
    static NSApplication* application;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        application = [[self alloc] init];
        NSApp = application;
    });
    return application;
}

- (void)run {
    if ([self.delegate respondsToSelector:@selector(applicationDidFinishLaunching:)]) {
        [self.delegate applicationDidFinishLaunching:nil];
    }
}

- (void)stop:(id)sender { (void)sender; }
- (void)postEvent:(NSEvent*)event atStart:(BOOL)atStart {
    (void)event;
    (void)atStart;
}
- (void)activateIgnoringOtherApps:(BOOL)flag { (void)flag; }
@end

