// A hook request the plan owns. Everything a public spec points at is copied,
// so the caller's buffers need not outlive hk_plan_add_hook.

#ifndef HK_CORE_HOOK_SPEC_H
#define HK_CORE_HOOK_SPEC_H

#include <stdbool.h>
#include <stddef.h>

#include "../../include/HookKit/HookKitPlan.h"

struct hk_spec_block;

typedef struct {
    hk_hook_spec_t spec;
    struct hk_spec_block *blocks;  // every allocation spec points into
} hk_owned_spec_t;

// UNAVAILABLE for a target kind that has no plan route (Swift vtables go
// through HookKitSwift.h). On failure *out still needs hk_owned_spec_free.
hk_status_t hk_owned_spec_copy(const hk_hook_spec_t *source, hk_owned_spec_t *out);
void hk_owned_spec_free(hk_owned_spec_t *owned);

// ObjC targets carry their own availability; every other kind uses the spec's.
hk_availability_t hk_spec_availability(const hk_hook_spec_t *spec);

// False for an absolute memory patch, which names no image to check against.
bool hk_spec_has_image_scope(const hk_hook_spec_t *spec);

// The address with PAC removed when the request allows it.
uintptr_t hk_address_target_entry(const hk_address_target_t *target);

#endif // HK_CORE_HOOK_SPEC_H
