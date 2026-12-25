// What the Objective-C compatibility facade needs from the core beyond the
// public API.

#ifndef HK_CORE_COMPAT_H
#define HK_CORE_COMPAT_H

#include <stdbool.h>

#include "../../include/HookKit/HookKitPlan.h"

// Makes the hook publish its original to `cell` instead of its original slot. A
// 2.x replacement reads the caller's own cell. Call before commit; NULL keeps
// the slot. `cell` is borrowed until the commit returns.
void hk_hook_publish_original_to(hk_hook_t *hook, void **cell);

bool hk_runtime_image_loaded(const hk_runtime_t *runtime,
                             const hk_image_selector_t *selector);

#endif // HK_CORE_COMPAT_H
