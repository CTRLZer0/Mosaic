#import "GuestObject.h"

#include <iostream>

extern "C" int mosaic_guest_add(int left, int right);

int main() {
    const int result = mosaic_guest_add(19, 2);
    const NSInteger objectResult = [MosaicGuestObject answer];
    if (result != 42 || objectResult != 42) {
        return 13;
    }
    std::cout << "guest dylib returned " << result << " and Objective-C "
              << objectResult << '\n';
    return 0;
}
