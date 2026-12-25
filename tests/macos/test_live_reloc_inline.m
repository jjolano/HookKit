// Live relocating-inline test for arm64 macOS. The trampoline page comes from
// vm_allocate + vm_protect(R-X), which macOS refuses to execute on arm64e
// (MAP_JIT-less W^X). iOS honors the R-W -> R-X transition.
#import <Foundation/Foundation.h>

#include <assert.h>
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>

#include "../../src/internal/HKPointerAuth.h"
#include "../../src/engines/HKRelocInlineEngine.h"
#include "../../src/native/hk_native.h"

__attribute__((noinline))
static int reloc_replacement(int value) {
    return value + 300;
}

static hk_mutation_state_t native_write(void *ctx, uintptr_t address,
                         const uint8_t *data, size_t size) {
    (void)ctx;
    return hk_native_patch_memory((void *)address, data, size);
}

static uintptr_t live_reloc_alloc(void *ctx, size_t size, uintptr_t near,
                                   hk_artifact_mapping_t *mapping) {
    (void)ctx;
    uintptr_t page = hk_native_reloc_alloc(size, near, &mapping->size);
    if (page) {
        mapping->kind = HK_MAPPING_ANONYMOUS;
        mapping->base = page;
    }
    return page;
}

static bool live_reloc_seal(void *ctx, uintptr_t page, size_t size) {
    (void)ctx;
    (void)size;
    return hk_native_reloc_seal(page);
}

static void live_reloc_free(void *ctx, uintptr_t page, size_t size) {
    (void)ctx;
    (void)size;
    hk_native_reloc_free(page);
}

static void test_reloc_inline_hook(void *targets) {
    int (*reloc_target)(int) =
        (int (*)(int))dlsym(targets, "hk_live_reloc_target");
    assert(reloc_target);

    const int baseline = reloc_target(2);
    hk_reloc_plan_t plan;
    uintptr_t target = hk_pac_strip_code((uintptr_t)reloc_target);
    uintptr_t replacement = hk_pac_strip_code((uintptr_t)reloc_replacement);
    hk_reloc_pages_t pages = {live_reloc_alloc, live_reloc_seal, live_reloc_free, NULL};
    assert(hk_reloc_prepare(target, (void *)replacement, NULL, 0, &pages, &plan) == HK_RELOC_OK);
    assert(plan.continuation.original_entry != 0);
    assert(hk_reloc_commit(&plan, native_write, NULL, NULL) == HK_MUTATION_COMPLETE);
    assert(reloc_target(2) == 302);
    int (*original)(int) = (int (*)(int))hk_pac_make_callable(plan.continuation.original_entry);
    assert(original(2) == baseline);
    // A page the patched entry still branches to is never reclaimed.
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
        test_reloc_inline_hook(targets);
        printf("HookKit macOS live reloc-inline: PASS\n");
    }
    return 0;
}
