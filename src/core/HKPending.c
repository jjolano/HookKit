// Hooks whose target was absent when their plan was released. They retry
// through the same lifecycle a first attempt takes.

#include <stdlib.h>

#include "HKHook.h"
#include "HKReportInternal.h"
#include "HKRuntimeInternal.h"

bool hk_runtime_adopt_pending_hook(hk_runtime_t *runtime, hk_hook_t *hook) {
    if (runtime->pending_count == runtime->pending_capacity) {
        const size_t capacity =
            runtime->pending_capacity ? runtime->pending_capacity * 2 : 4;
        hk_hook_t **grown = realloc(runtime->pending, capacity * sizeof(*grown));
        if (!grown) {
            return false;
        }
        runtime->pending = grown;
        runtime->pending_capacity = capacity;
    }
    // Both point into the plan being released.
    hook->request.spec.domain = NULL;
    hook->request.spec.commit_after = NULL;
    hook->request.spec.commit_after_count = 0;
    runtime->pending[runtime->pending_count++] = hook;
    return true;
}

void hk_runtime_free_pending_hooks(hk_runtime_t *runtime) {
    for (size_t i = 0; i < runtime->pending_count; i++) {
        hk_hook_destroy(runtime->pending[i]);
    }
    free(runtime->pending);
}

// Only a hook whose target is still absent stays queued. A target that is
// present and cannot be hooked will not improve by waiting.
hk_status_t hk_runtime_drain_pending(hk_runtime_t *runtime, hk_report_t **out_report) {
    if (out_report) {
        *out_report = NULL;
    }
    if (!runtime) {
        return HK_STATUS_INVALID_ARGUMENT;
    }
    if (runtime->pending_count == 0) {
        return HK_STATUS_OK;
    }
    hk_report_t *report = hk_report_create(runtime->pending_count);
    if (!report) {
        return HK_STATUS_OUT_OF_MEMORY;
    }

    size_t kept = 0;
    for (size_t i = 0; i < report->result_count; i++) {
        hk_hook_t *hook = runtime->pending[i];
        hk_hook_prepare(hook);
        if (hook->result.outcome == HK_OUTCOME_PREPARED) {
            hook->result.image_generation =
                hk_image_catalog_generation(runtime->catalog);
            hk_hook_commit(hook, runtime->catalog, report->artifacts);
        }
        report->results[i] = hook->result;
        if (hook->result.outcome == HK_OUTCOME_PENDING) {
            runtime->pending[kept++] = hook;
        } else {
            hk_hook_destroy(hook);
        }
    }
    runtime->pending_count = kept;
    hk_report_publish(report, &runtime->artifacts, out_report);
    return HK_STATUS_OK;
}
