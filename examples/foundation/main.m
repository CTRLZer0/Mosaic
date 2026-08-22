#import <Foundation/Foundation.h>

#include <stdio.h>

@interface NSString (MosaicGuestCategory)
- (BOOL)mosaic_hasGuestPrefix;
@end

@implementation NSString (MosaicGuestCategory)

- (BOOL)mosaic_hasGuestPrefix {
    return [self hasPrefix:@"Foundation guest"];
}

@end

int main(void) {
    @autoreleasepool {
        NSString* message =
            [NSString stringWithUTF8String:"Foundation guest ran inside Mosaic"];
        if (![message mosaic_hasGuestPrefix]) {
            return 8;
        }
        puts(message.UTF8String);
    }
    return 0;
}
