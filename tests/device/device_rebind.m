#include "../../src/engines/HKRebindEngine.h"
#include "../../src/resolvers/HKMachO.h"
#include "../../src/native/hk_native.h"

#import <objc/NSObject.h>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <stdio.h>
#include <stdlib.h>

static int (*g_original_puts)(const char *);
static unsigned g_replacement_hits;

static int replacement_puts(const char *message) {
    g_replacement_hits++;
    return g_original_puts(message);
}

static hk_mutation_state_t write_pointer(void *ctx, uintptr_t address, uint64_t value) {
    (void)ctx;
    return hk_native_patch_pointer((void *)address, (void *)(uintptr_t)value);
}

int main(void) {
    (void)[NSObject class];
    uint32_t image_index = UINT32_MAX;
    const struct mach_header_64 *header = NULL;
    for (uint32_t i = 0; i < _dyld_image_count(); i++) {
        const struct mach_header_64 *candidate =
            (const struct mach_header_64 *)_dyld_get_image_header(i);
        if (candidate && candidate->magic == MH_MAGIC_64 &&
            candidate->filetype == MH_EXECUTE) {
            image_index = i;
            header = candidate;
            break;
        }
    }
    if (!header || header->magic != MH_MAGIC_64) {
        puts("HookKit rebind: FAIL (main image)");
        return 1;
    }

    intptr_t slide = _dyld_get_image_vmaddr_slide(image_index);
    hk_macho_loaded_image_t image;
    if (hk_macho_describe_loaded_image(header, (uintptr_t)slide, &image) != HK_MACHO_OK ||
        !image.mapped || (uintptr_t)header < image.start || image.end <= (uintptr_t)header) {
        puts("HookKit rebind: FAIL (image span)");
        return 1;
    }

    hk_rebind_image_t target = {
        .header = header,
        .slide = (uintptr_t)slide,
        .path = _dyld_get_image_name(image_index),
        .include_shared_cache_got = true,
    };
    hk_import_use_list_t uses = {0};
    hk_rebind_plan_t *plan = NULL;
    hk_rebind_status_t prepare = hk_rebind_find_uses(
        &target, "puts", HK_SYMBOL_NAME_C, &uses);
    if (prepare == HK_REBIND_OK) prepare = hk_rebind_capture(&uses, &plan);
    free(uses.items);
    if (prepare != HK_REBIND_OK || !plan->originals_agree) {
        printf("HookKit rebind: FAIL (prepare=%d)\n", prepare);
        free(plan);
        return 1;
    }

    g_original_puts = (int (*)(const char *))(uintptr_t)plan->original;
    if (!g_original_puts) {
        puts("HookKit rebind: FAIL (missing original)");
        free(plan);
        return 1;
    }

    puts("HookKit rebind before");
    hk_artifact_sink_t sink = {0};
    hk_mutation_state_t state = hk_rebind_commit(
        plan, (void *)(uintptr_t)replacement_puts, write_pointer, NULL, &sink);
    free(plan);
    if (state != HK_MUTATION_COMPLETE) {
        printf("HookKit rebind: FAIL (commit=%d)\n", state);
        return 1;
    }

    puts("HookKit rebind after");
    if (g_replacement_hits != 1) {
        g_original_puts("HookKit rebind: FAIL (replacement not called)");
        return 1;
    }
    g_original_puts("HookKit rebind: PASS");
    return 0;
}
