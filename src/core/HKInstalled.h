// What outlives the plan, hook and runtime of an active hook: its replacement
// keeps calling through the original slot for as long as the process runs.

#ifndef HK_CORE_INSTALLED_H
#define HK_CORE_INSTALLED_H

#include <stdbool.h>

#include "../../include/HookKit/HookKitPlan.h"
#include "../../include/HookKit/HookKitResults.h"

// A plain pointer because providers are given its address and store the
// original themselves. HookKit reads and writes it atomically.
struct hk_original_slot {
    void *original;
};

struct hk_installed_hook {
    struct hk_original_slot slot;
    bool retained;
    hk_hook_result_t result;
    struct hk_installed_hook *next;
};

// Allocated before a hook that asks for its original is activated, and owned by
// the hook until retained.
hk_installed_hook_t *hk_installed_record_alloc(void);

// Once the target may call the replacement, the record can never be freed.
void hk_installed_record_retain(hk_installed_hook_t *record,
                                const hk_hook_result_t *result);

#endif // HK_CORE_INSTALLED_H
