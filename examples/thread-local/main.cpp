#include <pthread.h>

#include <cstdio>

thread_local int guestValue = 40;
thread_local int zeroFilledGuestValue;
int constructorCount;
int destructorCount;

struct GuestThreadObject {
    GuestThreadObject() : value(17) { ++constructorCount; }
    ~GuestThreadObject() { ++destructorCount; }

    int value;
};

thread_local GuestThreadObject guestObject;

void* runWorker(void*) {
    if (guestValue != 40 || zeroFilledGuestValue != 0 || guestObject.value != 17 ||
        constructorCount != 2) {
        return reinterpret_cast<void*>(1);
    }
    guestValue = 7;
    zeroFilledGuestValue = 9;
    guestObject.value = 21;
    return guestValue == 7 && zeroFilledGuestValue == 9 ? nullptr : reinterpret_cast<void*>(2);
}

int main() {
    if (guestValue != 40 || zeroFilledGuestValue != 0 || guestObject.value != 17 ||
        constructorCount != 1) {
        return 3;
    }
    guestValue = 41;
    zeroFilledGuestValue = 11;
    pthread_t thread{};
    if (pthread_create(&thread, nullptr, &runWorker, nullptr) != 0) {
        return 4;
    }
    void* workerResult = nullptr;
    if (pthread_join(thread, &workerResult) != 0 || workerResult != nullptr || guestValue != 41 ||
        zeroFilledGuestValue != 11 || guestObject.value != 17 || destructorCount != 1) {
        return 5;
    }
    std::puts("Thread-local guest storage is isolated");
    return 0;
}
