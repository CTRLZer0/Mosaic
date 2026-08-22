#import <Foundation/Foundation.h>

#include <stdio.h>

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

@interface MosaicCounter (MosaicGuestCategory)
- (NSInteger)doubledValue;
@end

@implementation MosaicCounter (MosaicGuestCategory)

- (NSInteger)doubledValue {
    return [self value] * 2;
}

@end

int main(void) {
    @autoreleasepool {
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
