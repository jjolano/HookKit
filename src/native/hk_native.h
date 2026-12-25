// Changing code and live pointers in this process's memory.
//
// iOS never executes a writable page, so while a page is being patched nothing
// on it can run, whether or not it is the function being patched. All other
// threads are paused for that long.
//
// arm64 only. Elsewhere everything here reports failure.

#ifndef hk_native_h
#define hk_native_h

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../../include/HookKit/HookKitResults.h"
#include "hk_arm64.h"

HK_INTERNAL bool hk_native_supported(void);

// Whether every page of the range is mapped with that permission. Asks the
// kernel instead of touching the range, so any address may be passed.
HK_INTERNAL bool hk_native_range_readable(const void *address, size_t size);
HK_INTERNAL bool hk_native_range_executable(const void *address, size_t size);
// Both permissions from one walk of the kernel VM regions.
HK_INTERNAL bool hk_native_range_readable_executable(const void *address, size_t size);

// Both patch functions need the caller to hold hk_ownership_lock: two patches to
// one page would undo each other's protection. NONE means nothing was written;
// UNKNOWN that the bytes may be in place but the page may not be as it was.

// Pauses the other threads meanwhile, and writes nothing if it cannot. A thread
// stopped inside the bytes being replaced continues in the new ones, which it
// only survives if they are a single instruction. When the kernel will not make
// the page writable, replaces it with a patched copy.
HK_INTERNAL hk_mutation_state_t hk_native_patch_memory(void *target, const void *data,
                                                       size_t size);

// For memory other threads are reading: they keep running and see the old pointer
// or the new one. Never falls back to replacing the page. `slot` must be aligned.
HK_INTERNAL hk_mutation_state_t hk_native_patch_pointer(void *slot, void *value);

// A writable page for one trampoline of up to `size` bytes, within reach of a B
// at `near` if there is room. Returns 0 on failure.
HK_INTERNAL uintptr_t hk_native_reloc_alloc(size_t size, uintptr_t near,
                                            size_t *mapped_size);
// Switch a trampoline page between executable and writable.
HK_INTERNAL bool hk_native_reloc_seal(uintptr_t page);
HK_INTERNAL bool hk_native_reloc_unprotect(uintptr_t page);
HK_INTERNAL void hk_native_reloc_free(uintptr_t page);

#endif
