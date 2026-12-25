#include "HKReportInternal.h"

#include <stdlib.h>

hk_report_t *hk_report_create(size_t count) {
    hk_report_t *report = calloc(1, sizeof(*report));
    if (!report) {
        return NULL;
    }
    report->result_count = count;
    report->results = calloc(count ? count : 1, sizeof(*report->results));
    report->artifacts = hk_artifact_ledger_create();
    if (!report->results || !report->artifacts) {
        hk_report_release(report);
        return NULL;
    }
    return report;
}

void hk_report_publish(hk_report_t *report, hk_artifact_history_t *history,
                       hk_report_t **out_report) {
    hk_artifact_ledger_publish(report->artifacts, history);
    if (out_report) {
        *out_report = report;
    } else {
        hk_report_release(report);
    }
}

void hk_report_release(hk_report_t *report) {
    if (!report) {
        return;
    }
    hk_artifact_ledger_destroy(report->artifacts);
    free(report->results);
    free(report);
}

hk_status_t hk_report_copy_artifacts(const hk_report_t *report,
                                     hk_artifact_snapshot_t **out_snapshot) {
    if (out_snapshot) {
        *out_snapshot = NULL;
    }
    if (!report || !out_snapshot) {
        return HK_STATUS_INVALID_ARGUMENT;
    }
    return hk_artifact_snapshot_from_ledger(report->artifacts, out_snapshot);
}
