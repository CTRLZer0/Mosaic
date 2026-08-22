#import <Foundation/Foundation.h>

#include <stdio.h>

int main(void) {
    @autoreleasepool {
        NSString* message =
            [NSString stringWithUTF8String:"Foundation guest ran inside Mosaic"];
        if (![message hasPrefix:@"Foundation guest"]) {
            return 8;
        }
        puts(message.UTF8String);
    }
    return 0;
}
