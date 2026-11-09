// Internal layout of hk_report_t (public: opaque, HookKitRuntime.h).
// Shared by the plan lifecycle and the deferred-hook drain in HKPlan.c.

#ifndef HK_CORE_REPORT_INTERNAL_H
#define HK_CORE_REPORT_INTERNAL_H

#include <stddef.h>

#include "../../include/HookKit/HookKitRuntime.h"
#include "../../include/HookKit/HookKitResults.h"
#include "HKArtifactLedger.h"

// A flat snapshot of hk_hook_result_t values -- not pointers back into live
// hk_hook_t objects. hk_hook_result_t owns no heap allocations: its string
// views point at static engine diagnostics, and continuation data is carried
// by value. A plain array of value copies is therefore sufficient today.
//
// `artifacts` is the report's artifact ledger (spec section 7), or NULL when
// the phase produced none. Commit transfers its populated ledger; analyze and
// prepare pass NULL because they make no mutations.
struct hk_report {
    hk_hook_result_t *results;
    size_t result_count;
    hk_artifact_ledger_t *artifacts;
};

// Internal constructor (not public API -- callers get reports only via
// hk_plan_analyze/prepare/commit/hk_runtime_drain_pending). `ledger` may be
// NULL for analyze/prepare reports; the commit paths pass the populated
// ledger and transfer ownership on success. NULL on OOM; on failure the
// caller retains ownership of `ledger`.
hk_report_t *hk_report_create(const hk_hook_result_t *results, size_t count,
                              hk_artifact_ledger_t *ledger);

#endif // HK_CORE_REPORT_INTERNAL_H
