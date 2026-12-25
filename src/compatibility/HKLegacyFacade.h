// The part of the 2.x facade that needs no Objective-C: runs legacy hook
// operations as one 3.0 plan.

#ifndef HK_LEGACY_FACADE_H
#define HK_LEGACY_FACADE_H

#include <stddef.h>

#include "../../include/HookKit/HookKit.h"
#include "../../include/HookKit/HookKitLegacyTypes.h"

typedef struct {
    void *target;    // the function, or with a selector the class to dispatch on
    void *selector;  // NULL for a function
    void *replacement;
    // Optional. Cleared first, and filled before the replacement goes live.
    void **out_original;
    hookkit_status_t status;  // filled by hk_legacy_apply
} hk_legacy_operation_t;

// Returns the operation's own status for one, and for several HK_OK, HK_ERR or
// HK_ERR_PARTIAL by whether all, none or some succeeded. `backend_ids` is an
// optional list of backends to use.
hookkit_status_t hk_legacy_apply(hk_legacy_operation_t *operations, size_t count,
                                 const char *backend_ids);

#endif // HK_LEGACY_FACADE_H
