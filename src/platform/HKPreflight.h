// Read-only checks on a function before a hooking library is asked to patch it.

#ifndef HK_PLATFORM_PREFLIGHT_H
#define HK_PLATFORM_PREFLIGHT_H

#include <stddef.h>
#include <stdint.h>

// Zero when both addresses are aligned, mapped and executable, and differ.
// Otherwise EINVAL (alignment, or a function hooked with itself) or EFAULT.
int hk_preflight_entry(uintptr_t target, uintptr_t replacement);

// The same for Dobby, whose relocator overwrites `window` bytes without
// noticing where the function ends or that an instruction is PC-relative. Adds
// EOPNOTSUPP for those, and EPERM off the main thread: it neither patches
// atomically nor stops other threads, and the main thread stands in for "no
// other thread is in the function yet".
int hk_preflight_fixed_window(uintptr_t target, uintptr_t replacement, size_t window);

#endif // HK_PLATFORM_PREFLIGHT_H
