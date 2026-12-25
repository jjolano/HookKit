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
// the phase makes no mutations (analyze and prepare).
struct hk_report {
    hk_hook_result_t *results;
    size_t result_count;
    hk_artifact_ledger_t *artifacts;
};

// Internal constructors (not public API -- callers get reports only via
// hk_plan_analyze/prepare/commit/hk_runtime_drain_pending). Every phase
// creates its report first and works in it, so running out of memory is
// reported before anything is mutated. The caller fills all `count` results.
// The second form also creates the ledger a commit records into. NULL on OOM.
hk_report_t *hk_report_create(size_t count);
hk_report_t *hk_report_create_with_ledger(size_t count);

#endif // HK_CORE_REPORT_INTERNAL_H
