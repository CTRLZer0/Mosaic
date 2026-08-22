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
        NSString* message = [NSString stringWithUTF8String:"Foundation guest ran inside Mosaic"];
        if (![message mosaic_hasGuestPrefix]) {
            return 8;
        }
        NSBundle* bundle = [NSBundle mainBundle];
        NSString* resourcePath = [bundle pathForResource:@"GuestResource" ofType:@"txt"];
        NSString* resource = [NSString stringWithContentsOfFile:resourcePath
                                                       encoding:NSUTF8StringEncoding
                                                          error:nil];
        if (![bundle.bundleIdentifier isEqualToString:@"dev.mosaic.Foundation"] ||
            ![resource hasPrefix:@"resource from guest bundle"]) {
            return 9;
        }
        puts(message.UTF8String);
        puts(resource.UTF8String);
    }
    return 0;
}
