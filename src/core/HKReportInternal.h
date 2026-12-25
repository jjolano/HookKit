#ifndef HK_CORE_REPORT_INTERNAL_H
#define HK_CORE_REPORT_INTERNAL_H

#include <stddef.h>

#include "../../include/HookKit/HookKitResults.h"
#include "../../include/HookKit/HookKitRuntime.h"
#include "HKArtifactLedger.h"

// A finished phase: one result per hook, copied, and the artifacts it recorded.
struct hk_report {
    hk_hook_result_t *results;
    size_t result_count;
    hk_artifact_ledger_t *artifacts;
};

// Created before a phase touches anything, so that running out of memory always
// means nothing was mutated. The caller fills all `count` results.
hk_report_t *hk_report_create(size_t count);

// Adds the artifacts to the runtime's history and hands the report to the
// caller, or releases it when `out_report` is NULL.
void hk_report_publish(hk_report_t *report, hk_artifact_history_t *history,
                       hk_report_t **out_report);

#endif // HK_CORE_REPORT_INTERNAL_H
