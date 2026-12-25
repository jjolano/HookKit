#include <assert.h>
#include <stdio.h>
#include "test_code.h"

static uintptr_t branch_destination(uintptr_t at) {
    uint32_t insn;
    memcpy(&insn, (void *)at, sizeof(insn));
    if ((insn & 0xfc000000u) == 0x14000000u) {
        int32_t offset = (int32_t)((insn & 0x03ffffffu) << 6) >> 6;
        return (uintptr_t)((intptr_t)at + (intptr_t)offset * 4);
    }
    uint64_t destination;
    memcpy(&destination, (void *)(at + 8), sizeof(destination));
    return (uintptr_t)destination;
}

static void test_thunk_and_continuation(void) {
    uint8_t *arena = aligned_alloc(16, 64 + ((HK_RELOC_PAGE_BYTES + 15) & ~(size_t)15));
    assert(arena);
    uint32_t *fn = (uint32_t *)arena;
    fn[0] = fn[1] = A64_NOP;
    uintptr_t target = (uintptr_t)fn;
    uintptr_t replacement = target + HK_A64_BRANCH_REACH_BYTES;
    test_pages_t fixture = {.supplied_page = arena + 64};
    hk_reloc_pages_t pages = test_pages(&fixture);
    hk_reloc_plan_t plan;
    assert(hk_reloc_prepare(target, (void *)replacement, NULL, 0, &pages, &plan) == HK_RELOC_OK);
    assert(fn[0] == A64_NOP);
    assert(branch_destination(plan.continuation.original_entry + 4) == target + 4);
    hk_artifact_sink_t sink = {0};
    assert(hk_reloc_commit(&plan, test_write, NULL, &sink) == HK_MUTATION_COMPLETE);
    assert(branch_destination(target) == plan.continuation.page);
    assert(branch_destination(plan.continuation.page) == replacement);
    free(arena);
}

static void test_far_page_refused(void) {
    size_t offset = HK_A64_BRANCH_REACH_BYTES + 64u;
    size_t size = offset + ((HK_RELOC_PAGE_BYTES + 15) & ~(size_t)15);
    uint8_t *arena = aligned_alloc(16, size);
    assert(arena);
    uint32_t *fn = (uint32_t *)arena;
    fn[0] = A64_NOP;
    test_pages_t fixture = {.supplied_page = arena + offset};
    hk_reloc_pages_t pages = test_pages(&fixture);
    hk_reloc_plan_t plan;
    assert(hk_reloc_prepare((uintptr_t)fn, (void *)((uintptr_t)fn + HK_A64_BRANCH_REACH_BYTES),
                            NULL, 0, &pages, &plan) == HK_RELOC_NON_ATOMIC);
    assert(fn[0] == A64_NOP && fixture.free_calls == 1);
    free(arena);
}

static void test_prologue_refusals_and_relocation(void) {
    uint32_t fn[] = {0x90000000u, A64_NOP, A64_RET};
    test_pages_t fixture = {0};
    hk_reloc_pages_t pages = test_pages(&fixture);
    hk_reloc_plan_t plan;
    uintptr_t target = (uintptr_t)fn;
    uint32_t wrong = A64_RET;
    assert(hk_reloc_prepare(target, (void *)(target + 4), (uint8_t *)&wrong, 4, &pages, &plan) == HK_RELOC_PRECONDITION_FAILED);
    for (uintptr_t offset = 1; offset < 4; offset++) {
        assert(hk_reloc_prepare(target + offset, (void *)(target + 4), NULL, 0, &pages, &plan) == HK_RELOC_MISALIGNED);
    }
    assert(hk_reloc_prepare(target, (void *)(target + 4), NULL, 0, &pages, &plan) == HK_RELOC_OK);
    assert(*(uint32_t *)plan.continuation.original_entry != fn[0]);
    hk_reloc_free_continuation(&plan.continuation, &pages);
    fn[0] = A64_RET;
    assert(hk_reloc_prepare(target, (void *)(target + 4), NULL, 0, &pages, &plan) == HK_RELOC_TARGET_TOO_SHORT);
    fn[0] = 0xD4200000u;
    assert(hk_reloc_prepare(target, (void *)(target + 4), NULL, 0, &pages, &plan) == HK_RELOC_TRAP_STUB);
}

int main(void) {
    test_thunk_and_continuation();
    test_far_page_refused();
    test_prologue_refusals_and_relocation();
    puts("all reloc inline engine tests passed");
    return 0;
}
