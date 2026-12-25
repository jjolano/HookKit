// Process-lifetime installed records -- Milestone 4's "Original slots"
// (and the installed-hook handle that carries them).
//
// The hard requirement these exist to satisfy (docs/3.0/PUBLIC_C_ABI.md):
// "Active installation data and original slots that live replacements still
// use must survive runtime wrapper release." A replacement installed by a
// hook keeps calling through its original slot long after the hk_plan_t /
// hk_runtime_t / hk_hook_t wrappers that created it are gone. So these
// records CANNOT be owned by the plan/hook -- they are allocated with
// process lifetime and intentionally retained in a process-global registry,
// never freed in production. hk_installed_reset_for_testing frees them so
// host tests stay leak-clean under ASan; production has no such call.
//
// The public types (hk_original_slot_t, hk_installed_hook_t) are opaque in
// HookKitPlan.h; this internal header completes them for src/core.

#ifndef HK_CORE_INSTALLED_H
#define HK_CORE_INSTALLED_H

#include <stdbool.h>

#include "../../include/HookKit/HookKitPlan.h"
#include "../../include/HookKit/HookKitResults.h"

#ifdef __cplusplus
extern "C" {
#endif

// Ordinary aligned storage also serves as the output cell for vendor ABIs
// that publish a callable original before activating their patch. HookKit
// accesses the cell with atomic loads and stores.
struct hk_original_slot {
    void *original;
};

// Allocated before activation for requested originals. Once the target may
// have activated, the registry owns this record for the process lifetime.
struct hk_installed_hook {
    struct hk_original_slot slot;
    bool retained;
    hk_hook_result_t result;
    struct hk_installed_hook *next;
};

hk_installed_hook_t *hk_installed_record_alloc(void);
void hk_installed_record_retain(hk_installed_hook_t *record,
                                const hk_hook_result_t *result);

// Test-only: frees every registered record. Not for production use -- these
// records are meant to outlive everything. Lets host tests assert
// leak-freedom under -fsanitize=address.
void hk_installed_reset_for_testing(void);

#ifdef __cplusplus
}
#endif

#endif // HK_CORE_INSTALLED_H
