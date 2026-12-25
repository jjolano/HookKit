#include <assert.h>
#include <stdio.h>
#include "test_code.h"
#include "../../src/engines/HKInlineEngine.h"

static void test_refusals_and_revalidation(void) {
    uint32_t code[] = {A64_NOP, A64_RET};
    uintptr_t target = (uintptr_t)code;
    hk_inline_plan_t plan;
    const uint32_t wrong = A64_RET;
    assert(hk_inline_prepare(target, target + 4, (const uint8_t *)&wrong, 4, &plan) == HK_INLINE_PRECONDITION_FAILED);
    assert(hk_inline_prepare(target, target + (1ull << 40), NULL, 0, &plan) == HK_INLINE_NON_ATOMIC);
    assert(code[0] == A64_NOP);
    assert(hk_inline_prepare(target, target + 4, NULL, 0, &plan) == HK_INLINE_OK);
    hk_artifact_sink_t sink = {0};
    assert(hk_inline_commit(&plan, test_refuse_write, NULL, &sink) == HK_MUTATION_NONE);
    assert(code[0] == A64_NOP);
    code[0] = A64_RET;
    assert(hk_inline_commit(&plan, test_write, NULL, &sink) == HK_MUTATION_NONE);
    assert(code[0] == A64_RET);
    code[0] = 0xD4200000u;
    assert(hk_inline_prepare(target, target + 4, NULL, 0, &plan) == HK_INLINE_TRAP_STUB);
}

static void test_terminal_does_not_relocate(void) {
    uint32_t code[] = {0x90000000u, A64_RET};
    hk_inline_plan_t plan;
    uintptr_t target = (uintptr_t)code;
    assert(hk_inline_prepare(target, target + 4, NULL, 0, &plan) == HK_INLINE_OK);
    hk_artifact_sink_t sink = {0};
    assert(hk_inline_commit(&plan, test_write, NULL, &sink) == HK_MUTATION_COMPLETE);
    assert((code[0] & 0xfc000000u) == 0x14000000u);
    assert(code[1] == A64_RET);
}

int main(void) {
    test_refusals_and_revalidation();
    test_terminal_does_not_relocate();
    puts("all inline engine tests passed");
    return 0;
}
