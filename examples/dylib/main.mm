#import "GuestObject.h"

#include <pthread.h>

#include <iostream>

extern "C" int mosaic_guest_add(int left, int right);
extern "C" int mosaic_guest_reexported_value();
extern "C" int mosaic_guest_thread_exchange(int value);

namespace {

void* runGuestDylibWorker(void*) {
    return mosaic_guest_thread_exchange(55) == 73
               ? nullptr
               : reinterpret_cast<void*>(1);
}

}  // namespace

int main() {
    const int result = mosaic_guest_add(19, 2);
    const NSInteger objectResult = [MosaicGuestObject answer];
    const int reexportedResult = mosaic_guest_reexported_value();
    if (mosaic_guest_thread_exchange(91) != 73) {
        return 14;
    }
    pthread_t thread{};
    if (pthread_create(&thread, nullptr, &runGuestDylibWorker, nullptr) != 0) {
        return 15;
    }
    void* threadResult = nullptr;
    if (pthread_join(thread, &threadResult) != 0 || threadResult != nullptr ||
        mosaic_guest_thread_exchange(92) != 91) {
        return 16;
    }
    if (result != 42 || objectResult != 42 || reexportedResult != 21) {
        return 13;
    }
    std::cout << "guest dylib returned " << result << " and Objective-C "
              << objectResult << ", re-export " << reexportedResult
              << ", isolated TLV" << '\n';
    return 0;
}
