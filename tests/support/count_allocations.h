// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

// Counts the allocations of each thread. It defines global functions: include it in one file of a test program.
#pragma once

#include <algorithm>
#include <cstdlib>
#include <new>

constexpr std::size_t largeAllocationSize = 256 * 1024;
inline thread_local std::size_t allocations = 0;
inline thread_local std::size_t largeAllocations = 0;
inline thread_local std::size_t largestAllocation = 0;

inline void countAllocation(std::size_t size) {
    ++allocations;
    if (size >= largeAllocationSize) ++largeAllocations;
    largestAllocation = std::max(largestAllocation, size);
}

#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
// The sanitizers need their own operators and call this function for each allocation.
extern "C" void __sanitizer_malloc_hook(const volatile void*, std::size_t size) { countAllocation(size); }
#else
void* operator new(std::size_t size) {
    countAllocation(size);
    if (void* ptr = std::malloc(size == 0 ? 1 : size)) return ptr;
    throw std::bad_alloc();
}

void operator delete(void* ptr) noexcept { std::free(ptr); }
void operator delete(void* ptr, std::size_t) noexcept { std::free(ptr); }
#endif
