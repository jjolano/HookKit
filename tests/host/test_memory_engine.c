#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../../src/engines/HKMemoryEngine.h"
#include "../../src/core/HKArtifactLedger.h"
#include "test_code.h"

#define REGION 4u
static const uint8_t ORIGINAL[REGION]    = {0x11, 0x22, 0x33, 0x44};
static const uint8_t REPLACEMENT[REGION] = {0xAA, 0xBB, 0xCC, 0xDD};

static hk_bytes_view_t view(const uint8_t *d, size_t n) {
    hk_bytes_view_t v; v.data = d; v.size = n; return v;
}
static const hk_bytes_view_t NONE_VIEW = {NULL, 0};

static void test_precondition_refuses_wrong_region(void) {
    uint8_t region[REGION];
    memcpy(region, ORIGINAL, REGION);
    hk_mempatch_plan_t plan;

    uint8_t wrong[REGION] = {0x11, 0x22, 0x33, 0x99};
    assert(hk_mempatch_prepare((uintptr_t)region, REGION, view(wrong, REGION), NONE_VIEW, &plan)
           == HK_MEMPATCH_PRECONDITION_FAILED);
    assert(memcmp(region, ORIGINAL, REGION) == 0);
    printf("  precondition-refuses-wrong-region: PASS\n");
}

static void test_mask_selects_which_bytes_matter(void) {
    uint8_t region[REGION];
    memcpy(region, ORIGINAL, REGION);
    hk_mempatch_plan_t plan;

    // expected differs from the region only in the last byte.
    uint8_t expected[REGION] = {0x11, 0x22, 0x33, 0xFF};
    uint8_t mask_ignore_last[REGION] = {0xFF, 0xFF, 0xFF, 0x00};
    assert(hk_mempatch_prepare((uintptr_t)region, REGION, view(expected, REGION),
                               view(mask_ignore_last, REGION), &plan) == HK_MEMPATCH_OK);

    uint8_t mask_full[REGION] = {0xFF, 0xFF, 0xFF, 0xFF};
    assert(hk_mempatch_prepare((uintptr_t)region, REGION, view(expected, REGION),
                               view(mask_full, REGION), &plan) == HK_MEMPATCH_PRECONDITION_FAILED);

    // A nibble mask compares only the high nibble.
    uint8_t expect_hi[REGION] = {0x11, 0x22, 0x33, 0x4A};
    uint8_t mask_hi[REGION]   = {0xFF, 0xFF, 0xFF, 0xF0};
    assert(hk_mempatch_prepare((uintptr_t)region, REGION, view(expect_hi, REGION),
                               view(mask_hi, REGION), &plan) == HK_MEMPATCH_OK);
    printf("  mask-selects-which-bytes-matter: PASS\n");
}

static void test_revalidation_refuses_a_changed_region(void) {
    uint8_t region[REGION];
    memcpy(region, ORIGINAL, REGION);
    hk_mempatch_plan_t plan;
    assert(hk_mempatch_prepare((uintptr_t)region, REGION, view(ORIGINAL, REGION), NONE_VIEW, &plan)
           == HK_MEMPATCH_OK);

    region[0] = 0xEE;
    hk_artifact_sink_t sink = {0};
    assert(hk_mempatch_commit(&plan, view(REPLACEMENT, REGION),
                              test_write, NULL, &sink) == HK_MUTATION_NONE);
    assert(region[0] == 0xEE && region[1] == 0x22);
    printf("  revalidation-refuses-a-changed-region: PASS\n");
}

static void test_write_refusal_and_size_mismatch(void) {
    uint8_t region[REGION];
    memcpy(region, ORIGINAL, REGION);
    hk_mempatch_plan_t plan;
    assert(hk_mempatch_prepare((uintptr_t)region, REGION, view(ORIGINAL, REGION), NONE_VIEW, &plan)
           == HK_MEMPATCH_OK);

    hk_artifact_sink_t sink = {0};
    assert(hk_mempatch_commit(&plan, view(REPLACEMENT, REGION),
                              test_refuse_write, NULL, &sink) == HK_MUTATION_NONE);
    assert(memcmp(region, ORIGINAL, REGION) == 0);

    uint8_t short_repl[2] = {0xAA, 0xBB};
    assert(hk_mempatch_commit(&plan, view(short_repl, 2),
                              test_write, NULL, &sink) == HK_MUTATION_NONE);
    assert(memcmp(region, ORIGINAL, REGION) == 0);
    printf("  write-refusal-and-size-mismatch: PASS\n");
}

int main(void) {
    test_precondition_refuses_wrong_region();
    test_mask_selects_which_bytes_matter();
    test_revalidation_refuses_a_changed_region();
    test_write_refusal_and_size_mismatch();
    printf("all memory engine tests passed\n");
    return 0;
}
