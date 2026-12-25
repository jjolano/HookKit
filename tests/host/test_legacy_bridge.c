// Runs HKLegacyFacade.c against the real plan, overriding runtime creation to
// register host seams.
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../src/core/HKRuntimeInternal.h"
#include "../../src/core/HKOwnership.h"
#include "../../src/engines/HKRelocInlineEngine.h"
#include "../../src/internal/HKPointerAuth.h"

static hk_status_t bridge_runtime(const hk_runtime_config_t *, const char *, hk_runtime_t **);
#define hk_runtime_create_with_backend_override bridge_runtime
#include "../../src/compatibility/HKLegacyFacade.c"
#undef hk_runtime_create_with_backend_override

// aligned_alloc is iOS 13+; this file also builds at the iOS 9
// rootful-legacy floor. posix_memalign is hidden by glibc under -std=c11.
static void *fixture_aligned_alloc(size_t alignment, size_t size) {
#if defined(__APPLE__)
    void *page = NULL;
    return posix_memalign(&page, alignment, size) == 0 ? page : NULL;
#else
    return aligned_alloc(alignment, size);
#endif
}

enum { WRITE_UNKNOWN, WRITE_PARTIAL, VERIFY_FAIL, REFUSE, SUCCESS };
static struct {
    uint32_t *targets[2];
    void *pages[2], *originals[2], *expected[2];
    unsigned allocations, frees, writes, mode;
} fixture;

static uintptr_t alloc_page(void *ctx, size_t size, uintptr_t near,
                             hk_artifact_mapping_t *mapping) {
    (void)ctx;
    unsigned i = near == (uintptr_t)fixture.targets[0] ? 0 : 1;
    assert(near == (uintptr_t)fixture.targets[i]);
    void *page = fixture_aligned_alloc(16, (size + 15) & ~(size_t)15);
    assert(page);
    fixture.pages[i] = page;
    fixture.expected[i] = (void *)hk_pac_make_callable((uintptr_t)page + HK_RELOC_THUNK_BYTES);
    fixture.allocations++;
    mapping->kind = HK_MAPPING_ANONYMOUS;
    mapping->base = (uintptr_t)page;
    mapping->size = size;
    return (uintptr_t)page;
}
static bool seal_page(void *ctx, uintptr_t page, size_t size) {
    (void)ctx; (void)page; (void)size; return true;
}
static void free_page(void *ctx, uintptr_t page, size_t size) {
    (void)ctx; (void)size;
    unsigned i = page == (uintptr_t)fixture.pages[0] ? 0 : 1;
    assert(page == (uintptr_t)fixture.pages[i]);
    free((void *)page);
    fixture.pages[i] = NULL;
    fixture.frees++;
}
static hk_mutation_state_t write_entry(void *ctx, uintptr_t target,
                                       const uint8_t *bytes, size_t size) {
    (void)ctx;
    unsigned i = target == (uintptr_t)fixture.targets[0] ? 0 : 1;
    assert(target == (uintptr_t)fixture.targets[i]);
    assert(fixture.originals[i] == fixture.expected[i]); // published before store
    fixture.writes++;
    if (fixture.mode == REFUSE) return HK_MUTATION_NONE;
    memcpy((void *)target, bytes, size);
    if (fixture.mode == VERIFY_FAIL) ((uint8_t *)target)[0] ^= 1;
    return fixture.mode == WRITE_UNKNOWN ? HK_MUTATION_UNKNOWN :
        fixture.mode == WRITE_PARTIAL ? HK_MUTATION_PARTIAL : HK_MUTATION_COMPLETE;
}
static hk_status_t bridge_runtime(const hk_runtime_config_t *config,
                                   const char *backends, hk_runtime_t **runtime) {
    (void)backends;
    hk_status_t status = hk_runtime_create(config, runtime);
    if (status != HK_STATUS_OK) return status;
    static hk_reloc_engine_ctx_t ctx = {
        .pages = {.alloc = alloc_page, .seal = seal_page, .free_page = free_page},
        .write = write_entry};
    assert(hk_runtime_register_engine(*runtime, &hk_reloc_inline_engine, &ctx));
    return HK_STATUS_OK;
}

int main(void) {
    for (unsigned single = 0; single < 2; single++) {
        for (unsigned mode = WRITE_UNKNOWN; mode <= SUCCESS; mode++) {
            memset(&fixture, 0, sizeof(fixture));
            fixture.mode = mode;
            size_t count = single ? 1 : 2;
            hk_legacy_operation_t operations[2] = {0};
            for (size_t i = 0; i < count; i++) {
                fixture.targets[i] = fixture_aligned_alloc(16, 96);
                assert(fixture.targets[i]);
                for (size_t j = 0; j < 24; j++) fixture.targets[i][j] = 0xD503201Fu;
                operations[i] = (hk_legacy_operation_t){
                    .target = fixture.targets[i],
                    .replacement = (void *)((uintptr_t)fixture.targets[i] + 64),
                    .out_original = &fixture.originals[i],
                };
            }
            hookkit_status_t expected = mode == SUCCESS ? HK_OK : mode == REFUSE ? HK_ERR_NOT_SUPPORTED :
                mode == WRITE_PARTIAL ? HK_ERR_PARTIAL : HK_ERR;
            hookkit_status_t status = hk_legacy_apply(operations, count, NULL);
            assert(status == (single ? expected : mode == SUCCESS ? HK_OK : HK_ERR));
            for (size_t i = 0; i < count; i++) assert(operations[i].status == expected);
            assert(fixture.allocations == count && fixture.writes == count);
            assert(fixture.frees == (mode == REFUSE ? count : 0));
            for (size_t i = 0; i < count; i++) {
                assert(fixture.originals[i] == (mode == REFUSE ? NULL : fixture.expected[i]));
                if (fixture.pages[i]) {
                    uint32_t instruction;
                    memcpy(&instruction, (uint8_t *)fixture.pages[i] + HK_RELOC_THUNK_BYTES, 4);
                    assert(instruction == 0xD503201Fu); // backing stays readable
                }
                free(fixture.pages[i]);
                free(fixture.targets[i]);
            }
            hk_ownership_reset_for_testing();
        }
    }
    puts("legacy bridge: batch/single originals survive PARTIAL, UNKNOWN, verification failure; NONE clears: PASS");
    return 0;
}
