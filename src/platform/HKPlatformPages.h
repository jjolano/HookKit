#ifndef HK_PLATFORM_PAGES_H
#define HK_PLATFORM_PAGES_H

#include "../engines/HKRelocInlineEngine.h"

// Trampolines in HookKit's own __TEXT where one is within reach of the target,
// else in a new anonymous page near it.
extern const hk_reloc_pages_t hk_platform_pages;

// Only the former, for requests that forbid new executable memory. Fails once
// every slot is in use.
extern const hk_reloc_pages_t hk_platform_static_pages;

#endif // HK_PLATFORM_PAGES_H
