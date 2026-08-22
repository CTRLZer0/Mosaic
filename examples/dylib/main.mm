#import "GuestObject.h"

#include <iostream>

extern "C" int mosaic_guest_add(int left, int right);
extern "C" int mosaic_guest_reexported_value();

int main() {
    const int result = mosaic_guest_add(19, 2);
    const NSInteger objectResult = [MosaicGuestObject answer];
    const int reexportedResult = mosaic_guest_reexported_value();
    if (result != 42 || objectResult != 42 || reexportedResult != 21) {
        return 13;
    }
    std::cout << "guest dylib returned " << result << " and Objective-C "
              << objectResult << ", re-export " << reexportedResult << '\n';
    return 0;
}
