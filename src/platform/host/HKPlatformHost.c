// Host builds have no engines of their own; tests register theirs.

#include "../../core/HKRuntimeInternal.h"

hk_status_t hk_platform_attach(hk_runtime_t *runtime) {
    (void)runtime;
    return HK_STATUS_OK;
}

void hk_platform_detach(hk_runtime_t *runtime) {
    (void)runtime;
}
