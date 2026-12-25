#import <Foundation/Foundation.h>

#include <assert.h>
#include <dlfcn.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../../src/internal/HKPointerAuth.h"
#include "../../src/engines/HKInlineEngine.h"
#include "../../src/engines/HKMemoryEngine.h"
#include "../../src/engines/HKObjCEngine.h"
#include "../../src/platform/HKPlatformObjC.h"
#include "../../src/engines/HKRebindEngine.h"
#include "../../src/native/hk_native.h"

__attribute__((noinline))
static int terminal_replacement(int value) {
    return value + 200;
}

static hk_mutation_state_t native_write(void *ctx, uintptr_t address,
                         const uint8_t *data, size_t size) {
    (void)ctx;
    return hk_native_patch_memory((void *)address, data, size);
}

static int (*g_busy_target)(int);
static bool g_stop;
static unsigned g_busy_threads;

static void *call_busy_target(void *unused) {
    assert(g_busy_target(1) == 27);
    __atomic_add_fetch(&g_busy_threads, 1, __ATOMIC_RELEASE);
    while (!__atomic_load_n(&g_stop, __ATOMIC_ACQUIRE)) {
        assert(g_busy_target(1) == 27);
    }
    return unused;
}

// Writes the bytes that are already there, so only the page protection changes.
static void test_patching_running_code(void *targets) {
    g_busy_target = (int (*)(int))dlsym(targets, "hk_live_terminal_target");
    assert(g_busy_target);
    void *address = (void *)hk_pac_strip_code((uintptr_t)g_busy_target);
    pthread_t threads[3];
    for (unsigned i = 0; i < 3; i++) {
        assert(pthread_create(&threads[i], NULL, call_busy_target, NULL) == 0);
    }
    while (__atomic_load_n(&g_busy_threads, __ATOMIC_ACQUIRE) != 3) {
    }
    uint32_t instruction;
    memcpy(&instruction, address, sizeof(instruction));
    for (unsigned i = 0; i < 500; i++) {
        assert(hk_native_patch_memory(address, &instruction, sizeof(instruction)) ==
               HK_MUTATION_COMPLETE);
    }
    __atomic_store_n(&g_stop, true, __ATOMIC_RELEASE);
    for (unsigned i = 0; i < 3; i++) {
        assert(pthread_join(threads[i], NULL) == 0);
    }
}

static void test_inline_hooks(void *targets) {
    int (*terminal_target)(int) =
        (int (*)(int))dlsym(targets, "hk_live_terminal_target");
    assert(terminal_target);

    assert(terminal_target(1) == 27);
    hk_inline_plan_t plan;
    uintptr_t target = hk_pac_strip_code((uintptr_t)terminal_target);
    uintptr_t replacement = hk_pac_strip_code((uintptr_t)terminal_replacement);
    assert(hk_inline_prepare(target, replacement, NULL, 0, &plan) == HK_INLINE_OK);
    hk_artifact_sink_t sink = {0};
    assert(hk_inline_commit(&plan, native_write, NULL, &sink) ==
           HK_MUTATION_COMPLETE);
    assert(terminal_target(1) == 201);
}

static volatile uint32_t g_memory_value = UINT32_C(0x11223344);

static hk_bytes_view_t bytes(const void *data, size_t size) {
    hk_bytes_view_t view = {(const uint8_t *)data, size};
    return view;
}

static void test_memory_hook(void) {
    const uint32_t original = UINT32_C(0x11223344);
    const uint32_t replacement = UINT32_C(0xaabbccdd);
    const hk_bytes_view_t no_mask = {NULL, 0};
    hk_mempatch_plan_t plan;
    assert(hk_mempatch_prepare((uintptr_t)&g_memory_value,
                               sizeof(g_memory_value),
                               bytes(&original, sizeof(original)), no_mask,
                               &plan) == HK_MEMPATCH_OK);
    hk_artifact_sink_t sink = {0};
    assert(hk_mempatch_commit(&plan, bytes(&replacement, sizeof(replacement)),
                              native_write, NULL, &sink) ==
           HK_MUTATION_COMPLETE);
    assert(g_memory_value == replacement);
}

@interface HKMacLiveProbe : NSObject
- (int)value;
@end

@implementation HKMacLiveProbe
- (int)value { return 7; }
@end

static int objc_replacement(id self, SEL selector) {
    (void)self;
    (void)selector;
    return 42;
}

static void test_objc_hook(void) {
    SEL selector = @selector(value);
    hk_objc_target_t target;
    memset(&target, 0, sizeof(target));
    target.struct_size = sizeof(target);
    target.struct_version = HK_ABI_VERSION_3_0;
    target.cls = (void *)[HKMacLiveProbe class];
    target.sel = (void *)selector;
    target.method_kind = HK_OBJC_INSTANCE_METHOD;
    target.inheritance_policy = HK_OBJC_LOCAL_METHOD_ONLY;
    target.availability = HK_AVAILABILITY_REQUIRED_NOW;

    HKMacLiveProbe *probe = [HKMacLiveProbe new];
    int (*send_value)(id, SEL) = (int (*)(id, SEL))objc_msgSend;
    assert(send_value(probe, selector) == 7);

    hk_objc_plan_t plan;
    assert(hk_objc_prepare(&hk_platform_objc, &target, &plan) == HK_OBJC_OK);
    void *original = NULL;
    hk_artifact_sink_t sink = {.original_cell = &original};
    assert(hk_objc_commit(&hk_platform_objc, &plan, (void *)objc_replacement,
                          &sink) == HK_MUTATION_COMPLETE);
    assert(original && send_value(probe, selector) == 42);
    assert(((int (*)(id, SEL))original)(probe, selector) == 7);

    class_replaceMethod([HKMacLiveProbe class], selector, (IMP)original, "i@:");
    assert(send_value(probe, selector) == 7);
}

static int (*g_original_puts)(const char *);
static unsigned g_puts_hits;

static int replacement_puts(const char *message) {
    g_puts_hits++;
    return g_original_puts(message);
}

static hk_mutation_state_t write_pointer(void *ctx, uintptr_t address, uint64_t value) {
    (void)ctx;
    return hk_native_patch_pointer((void *)address, (void *)(uintptr_t)value);
}

static void test_rebind_hook(void) {
    hk_image_catalog_t *catalog = hk_image_catalog_create();
    assert(catalog && hk_image_catalog_populate_from_dyld(catalog, NULL));
    hk_rebind_engine_ctx_t ctx = {.catalog = catalog, .write = write_pointer};
    hk_hook_spec_t spec = {0};
    spec.target.symbol.name = "puts";
    spec.target.symbol.name_convention = HK_SYMBOL_NAME_C;
    spec.target.symbol.caller_image_scope.kind = HK_IMAGE_MAIN_EXECUTABLE;
    spec.original_requirement = HK_ORIGINAL_DIRECT_PREDECESSOR;
    spec.replacement = (void *)replacement_puts;
    hk_prepare_diag_t diag = {0};
    void *prepared = NULL;
    assert(hk_rebind_engine.prepare(&ctx, &spec, &prepared, &diag) == HK_PREPARE_OK);
    hk_rebind_plan_t *plan = prepared;
    assert(plan->count > 0 && plan->originals_agree);
    g_original_puts = (int (*)(const char *))(uintptr_t)plan->original;
    assert(g_original_puts);
    hk_artifact_sink_t sink = {0};
    assert(hk_rebind_engine.commit(&ctx, &spec, prepared, &sink) == HK_MUTATION_COMPLETE);
    hk_rebind_engine.release(&ctx, prepared);
    hk_image_catalog_destroy(catalog);
    puts("HookKit macOS rebind probe");
    assert(g_puts_hits == 1);
}

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: %s /path/to/live-targets.dylib\n", argv[0]);
        return 2;
    }
    void *targets = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!targets) {
        fprintf(stderr, "dlopen: %s\n", dlerror());
        return 1;
    }
    @autoreleasepool {
        test_patching_running_code(targets);
        test_inline_hooks(targets);
        test_memory_hook();
        test_objc_hook();
        test_rebind_hook();
        g_original_puts("HookKit macOS live hooks: PASS");
    }
    return 0;
}
