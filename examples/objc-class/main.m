#import <Foundation/Foundation.h>

#include <stdio.h>

static BOOL classLoadRan = NO;
static BOOL subclassLoadRan = NO;
static BOOL categoryLoadRan = NO;
static NSInteger loadOrder = 0;

@interface MosaicCounter : NSObject {
@private
    NSInteger _value;
}

- (instancetype)initWithValue:(NSInteger)value;
- (void)increment;
- (NSInteger)value;
+ (NSInteger)expectedValue;

@end

@implementation MosaicCounter

+ (void)load {
    classLoadRan = YES;
    loadOrder = 1;
}

- (instancetype)initWithValue:(NSInteger)value {
    self = [super init];
    if (self != nil) {
        _value = value;
    }
    return self;
}

- (void)increment {
    ++_value;
}

- (NSInteger)value {
    return _value;
}

+ (NSInteger)expectedValue {
    return 42;
}

@end

@interface MosaicLoadedSubclass : MosaicCounter
@end

@implementation MosaicLoadedSubclass

+ (void)load {
    if (classLoadRan && loadOrder == 1) {
        subclassLoadRan = YES;
        loadOrder = 2;
    }
}

@end

@interface MosaicCounter (MosaicGuestCategory)
- (NSInteger)doubledValue;
@end

@implementation MosaicCounter (MosaicGuestCategory)

+ (void)load {
    if (subclassLoadRan && loadOrder == 2) {
        categoryLoadRan = YES;
        loadOrder = 3;
    }
}

- (NSInteger)doubledValue {
    return [self value] * 2;
}

@end

int main(void) {
    @autoreleasepool {
        if (!classLoadRan || !subclassLoadRan || !categoryLoadRan || loadOrder != 3) {
            return 8;
        }
        MosaicCounter* counter = [[MosaicCounter alloc] initWithValue:41];
        [counter increment];
        const NSInteger value = [counter value];
        if (value != [MosaicCounter expectedValue] || [counter doubledValue] != 84) {
            return 9;
        }
        printf("Objective-C guest class returned %ld\n", (long)value);
    }
    return 0;
}
