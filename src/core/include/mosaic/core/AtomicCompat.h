/*
 * Mosaic — portable atomic operations for shared-memory ring headers.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * The ring ABIs are consumed by Clang/GCC hosts (which provide the GNU
 * __atomic builtins) and by the Windows MSVC host. This header maps the small
 * set of operations used by those headers onto std::atomic_ref for MSVC C++
 * while keeping the GNU builtins on every other toolchain.
 */
#pragma once

#if defined(_MSC_VER) && defined(__cplusplus)
#include <atomic>

template <typename T>
static inline T mosaic_atomic_load(const T* pointer, std::memory_order order) {
    return std::atomic_ref<T>(*const_cast<T*>(pointer)).load(order);
}
template <typename T, typename U>
static inline void mosaic_atomic_store(T* pointer, U value, std::memory_order order) {
    std::atomic_ref<T>(*pointer).store(static_cast<T>(value), order);
}
template <typename T, typename U>
static inline T mosaic_atomic_fetch_add(T* pointer, U value, std::memory_order order) {
    return std::atomic_ref<T>(*pointer).fetch_add(static_cast<T>(value), order);
}
template <typename T>
static inline int mosaic_atomic_compare_exchange(T* pointer, T* expected, T desired,
                                                 std::memory_order success,
                                                 std::memory_order failure) {
    return std::atomic_ref<T>(*pointer).compare_exchange_strong(
               *expected, desired, success, failure)
               ? 1
               : 0;
}

#define MOSAIC_ATOMIC_LOAD(pointer, order) mosaic_atomic_load((pointer), (order))
#define MOSAIC_ATOMIC_STORE(pointer, value, order) \
    mosaic_atomic_store((pointer), (value), (order))
#define MOSAIC_ATOMIC_FETCH_ADD(pointer, value, order) \
    mosaic_atomic_fetch_add((pointer), (value), (order))
#define MOSAIC_ATOMIC_CAS(pointer, expected, desired, weak, success, failure) \
    mosaic_atomic_compare_exchange((pointer), (expected), (desired), (success), (failure))
#define MOSAIC_ORDER_RELAXED std::memory_order_relaxed
#define MOSAIC_ORDER_ACQUIRE std::memory_order_acquire
#define MOSAIC_ORDER_RELEASE std::memory_order_release
#define MOSAIC_ORDER_ACQ_REL std::memory_order_acq_rel
#elif defined(_MSC_VER)
#include <intrin.h>

/* C fallback for the Windows host. The ring fields are naturally aligned and
 * x86/x64 provide the required load/store ordering; the compiler barrier keeps
 * the access from being reordered across the atomic operation. */
static __forceinline uint64_t mosaic_atomic_load_impl(const volatile void* pointer,
                                                      size_t size) {
    _ReadWriteBarrier();
    uint64_t value = 0;
    if (size == 1) {
        value = *(const volatile uint8_t*)pointer;
    } else if (size == 4) {
        value = *(const volatile uint32_t*)pointer;
    } else if (size == 8) {
        value = *(const volatile uint64_t*)pointer;
    }
    _ReadWriteBarrier();
    return value;
}
static __forceinline void mosaic_atomic_store_impl(volatile void* pointer, uint64_t value,
                                                   size_t size) {
    _ReadWriteBarrier();
    if (size == 1) {
        *(volatile uint8_t*)pointer = (uint8_t)value;
    } else if (size == 4) {
        *(volatile uint32_t*)pointer = (uint32_t)value;
    } else if (size == 8) {
        *(volatile uint64_t*)pointer = value;
    }
    _ReadWriteBarrier();
}
static __forceinline uint64_t mosaic_atomic_fetch_add_u64(volatile uint64_t* pointer,
                                                          uint64_t value) {
    return (uint64_t)_InterlockedExchangeAdd64((volatile __int64*)pointer, (__int64)value);
}
static __forceinline int mosaic_atomic_compare_exchange_u32(volatile uint32_t* pointer,
                                                            uint32_t* expected,
                                                            uint32_t desired) {
    const uint32_t observed =
        (uint32_t)_InterlockedCompareExchange((volatile long*)pointer, (long)desired,
                                              (long)*expected);
    if (observed == *expected) return 1;
    *expected = observed;
    return 0;
}

#define MOSAIC_ATOMIC_LOAD(pointer, order) \
    mosaic_atomic_load_impl((const volatile void*)(pointer), sizeof(*(pointer)))
#define MOSAIC_ATOMIC_STORE(pointer, value, order) \
    mosaic_atomic_store_impl((volatile void*)(pointer), (uint64_t)(value), sizeof(*(pointer)))
#define MOSAIC_ATOMIC_FETCH_ADD(pointer, value, order) \
    mosaic_atomic_fetch_add_u64((volatile uint64_t*)(pointer), (uint64_t)(value))
#define MOSAIC_ATOMIC_CAS(pointer, expected, desired, weak, success, failure) \
    mosaic_atomic_compare_exchange_u32((volatile uint32_t*)(pointer), (expected), \
                                       (uint32_t)(desired))
#define MOSAIC_ORDER_RELAXED 0
#define MOSAIC_ORDER_ACQUIRE 1
#define MOSAIC_ORDER_RELEASE 2
#define MOSAIC_ORDER_ACQ_REL 3
#else
#define MOSAIC_ATOMIC_LOAD(pointer, order) __atomic_load_n((pointer), (order))
#define MOSAIC_ATOMIC_STORE(pointer, value, order) \
    __atomic_store_n((pointer), (value), (order))
#define MOSAIC_ATOMIC_FETCH_ADD(pointer, value, order) \
    __atomic_fetch_add((pointer), (value), (order))
#define MOSAIC_ATOMIC_CAS(pointer, expected, desired, weak, success, failure) \
    __atomic_compare_exchange_n((pointer), (expected), (desired), (weak), (success), (failure))
#define MOSAIC_ORDER_RELAXED __ATOMIC_RELAXED
#define MOSAIC_ORDER_ACQUIRE __ATOMIC_ACQUIRE
#define MOSAIC_ORDER_RELEASE __ATOMIC_RELEASE
#define MOSAIC_ORDER_ACQ_REL __ATOMIC_ACQ_REL
#endif
