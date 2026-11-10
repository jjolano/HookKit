// Function-slot resolver. The resolver itself is host-tested with a simulated
// PAC scheme and fake Mach range probes; no native code is linked.

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../../include/HookKit/HookKitResolver.h"
#include "../../src/internal/HKPointerAuth.h"
#include "../../src/native/hk_native.h"

static bool g_readable = true;
static bool g_executable = true;

bool hk_native_range_readable(const void *addr, size_t len) {
    (void)addr;
    (void)len;
    return g_readable;
}

bool hk_native_range_executable(const void *addr, size_t len) {
    (void)addr;
    (void)len;
    return g_executable;
}

static void code_a(void) {}
static void code_b(void) {}

static void *signed_code(void (*fn)(void), hk_pac_key_t key) {
    return (void *)hk_pac_sign_key((uintptr_t)fn, key, 0);
}

static void test_code_slot(void) {
    const void *slot = signed_code(code_a, HK_PAC_KEY_IA);
    void *out = (void *)0x1;
    assert(hk_resolve_function_slot(&slot, HK_FUNCTION_SLOT_CODE, &out) ==
           HK_STATUS_OK);
    assert(out == (void *)code_a);
    printf("  code-slot: PASS\n");
}

static void test_async_slot(void) {
    const void *slot = signed_code(code_b, HK_PAC_KEY_DA);
    void *out = NULL;
    assert(hk_resolve_function_slot(&slot, HK_FUNCTION_SLOT_ASYNC, &out) ==
           HK_STATUS_OK);
    assert(out == (void *)code_b);
    printf("  async-slot: PASS\n");
}

static void test_invalid_inputs(void) {
    void *out = (void *)0x1;
    assert(hk_resolve_function_slot(NULL, HK_FUNCTION_SLOT_CODE, &out) ==
           HK_STATUS_INVALID_ARGUMENT);
    assert(out == NULL);
    const void *slot = signed_code(code_a, HK_PAC_KEY_IA);
    assert(hk_resolve_function_slot(&slot, (hk_function_slot_kind_t)9, &out) ==
           HK_STATUS_INVALID_ARGUMENT);
    assert(hk_resolve_function_slot(&slot, HK_FUNCTION_SLOT_CODE, NULL) ==
           HK_STATUS_INVALID_ARGUMENT);

    g_readable = false;
    assert(hk_resolve_function_slot(&slot, HK_FUNCTION_SLOT_CODE, &out) ==
           HK_STATUS_UNAVAILABLE);
    assert(out == NULL);

    g_readable = true;
    g_executable = false;
    assert(hk_resolve_function_slot(&slot, HK_FUNCTION_SLOT_CODE, &out) ==
           HK_STATUS_UNAVAILABLE);
    g_executable = true;

    const void *empty = NULL;
    assert(hk_resolve_function_slot(&empty, HK_FUNCTION_SLOT_CODE, &out) ==
           HK_STATUS_UNAVAILABLE);
    printf("  invalid-inputs: PASS\n");
}

static void test_cxx_entry(void) {
    const void *vtable[3] = {
        signed_code(code_a, HK_PAC_KEY_IA),
        signed_code(code_b, HK_PAC_KEY_IA),
        NULL,
    };
    void *out = NULL;
    assert(hk_cxx_vtable_entry(vtable, 1, &out) == HK_STATUS_OK);
    assert(out == (void *)code_b);
    assert(hk_cxx_vtable_entry(NULL, 0, &out) == HK_STATUS_INVALID_ARGUMENT);
    printf("  cxx-entry: PASS\n");
}

static void test_swift_witness(void) {
    const void *table[2] = {
        (const void *)0x1234,  // conformance descriptor: never read as code
        signed_code(code_a, HK_PAC_KEY_IA),
    };
    void *out = NULL;
    assert(hk_swift_witness_entry(table, 0, false, &out) == HK_STATUS_OK);
    assert(out == (void *)code_a);

    const void *async_table[2] = {
        (const void *)0x1234,
        signed_code(code_b, HK_PAC_KEY_DA),
    };
    out = NULL;
    assert(hk_swift_witness_entry(async_table, 0, true, &out) == HK_STATUS_OK);
    assert(out == (void *)code_b);
    printf("  swift-witness: PASS\n");
}

static void test_entry_spec(void) {
    hk_hook_spec_t spec;
    memset(&spec, 0xAA, sizeof(spec));
    assert(!hk_resolved_entry_spec_init(&spec, "x", NULL, code_a));
    assert(hk_resolved_entry_spec_init(&spec, "x", code_a, code_b));
    assert(spec.target_kind == HK_TARGET_FUNCTION_ADDRESS);
    assert(spec.target.address.address == (uintptr_t)code_a);
    assert(spec.required_reach == HK_REACH_ENTRYPOINT);
    assert(spec.preferred_reach == HK_REACH_ENTRYPOINT);
    assert(spec.original_requirement == HK_ORIGINAL_CALLABLE_CONTINUATION);
    assert(strcmp(spec.stable_hook_id, "x") == 0);
    printf("  entry-spec: PASS\n");
}

int main(void) {
    puts("function slot tests:");
    test_code_slot();
    test_async_slot();
    test_invalid_inputs();
    test_cxx_entry();
    test_swift_witness();
    test_entry_spec();
    puts("function slot tests: PASS");
    return 0;
}
