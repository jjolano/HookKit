#include "HKInstalled.h"

#include <stdlib.h>

// Only so that leak checkers can still reach the records.
static hk_installed_hook_t *g_retained;

hk_installed_hook_t *hk_installed_record_alloc(void) {
    return calloc(1, sizeof(hk_installed_hook_t));
}

void hk_installed_record_retain(hk_installed_hook_t *record,
                                const hk_hook_result_t *result) {
    record->result = *result;
    record->retained = true;
    record->next = __atomic_load_n(&g_retained, __ATOMIC_RELAXED);
    while (!__atomic_compare_exchange_n(&g_retained, &record->next, record, true,
                                        __ATOMIC_RELEASE, __ATOMIC_RELAXED)) {
    }
}

void *hk_original_slot_load(const hk_original_slot_t *slot) {
    return slot ? __atomic_load_n(&slot->original, __ATOMIC_ACQUIRE) : NULL;
}

hk_status_t hk_installed_hook_copy_result(const hk_installed_hook_t *installed,
                                          hk_hook_result_t *out_result) {
    if (!installed || !out_result) {
        return HK_STATUS_INVALID_ARGUMENT;
    }
    *out_result = installed->result;
    return HK_STATUS_OK;
}
