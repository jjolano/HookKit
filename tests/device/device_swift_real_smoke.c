#include <HookKit/HookKit.h>
#include "device_test_support.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

extern void *hk_swift_probe_metadata(void);
extern int64_t hk_swift_probe_call_target(void);
extern void *hk_swift_probe_replacement(void);

#define fail(message) device_test_fail("HookKit real Swift smoke", (message))

enum outcome { NOT_PREPARED, OTHER_METHOD, HOOKED, BROKEN };

// Hooks what `target` names, sees whether that is the probe's target(), and puts
// the entry back.
static enum outcome try_target(const hk_swift_target_t *target, void *replacement) {
    hk_swift_plan_t *plan = NULL;
    if (hk_swift_prepare(target, &plan) != HK_STATUS_OK) {
        return NOT_PREPARED;
    }
    const bool untouched = hk_swift_probe_call_target() == 7;
    void *original = NULL;
    const hk_status_t committed = hk_swift_commit(plan, replacement, &original);
    hk_swift_plan_release(plan);
    if (!untouched || committed != HK_STATUS_OK || !original) {
        return BROKEN;
    }
    const bool hooked = hk_swift_probe_call_target() == 42;
    if (hk_swift_hook(target, original, NULL) != HK_STATUS_OK ||
        hk_swift_probe_call_target() != 7) {
        return BROKEN;
    }
    return hooked ? HOOKED : OTHER_METHOD;
}

int main(void) {
    void *metadata = hk_swift_probe_metadata();
    void *replacement = hk_swift_probe_replacement();
    if (!metadata || !replacement) {
        return fail("probe metadata");
    }
    if (hk_swift_probe_call_target() != 7) {
        return fail("baseline dispatch");
    }

    hk_swift_target_t target = hk_swift_target_init();
    target.metadata = metadata;

    // Initializers take entries too, so where target() is depends on the compiler.
    target.name_kind = HK_SWIFT_NAME_SLOT_INDEX;
    enum outcome by_index = NOT_PREPARED;
    while (by_index != HOOKED && target.slot_index < 16) {
        by_index = try_target(&target, replacement);
        if (by_index == BROKEN) {
            return fail("hook by index");
        }
        target.slot_index++;
    }
    if (by_index != HOOKED) {
        fprintf(stderr, "HookKit real Swift smoke: native error %d\n",
                hk_swift_last_error_code());
        return fail("target slot not found");
    }

    static const struct {
        const char *name;
        hk_swift_name_kind_t kind;
        bool require_unique;
        enum outcome expected;
    } names[] = {
        { "$s12HKSwiftProbeAAC6targetSiyF", HK_SWIFT_NAME_MANGLED_EXACT, true, HOOKED },
        { "_$s12HKSwiftProbeAAC6targetSiyF", HK_SWIFT_NAME_MANGLED_EXACT, true, HOOKED },
        { "$s12HKSwiftProbeAAC6target", HK_SWIFT_NAME_MANGLED_EXACT, true, NOT_PREPARED },
        { "HKSwiftProbe.target()", HK_SWIFT_NAME_DEMANGLED_SUBSTRING, true, HOOKED },
        // Also in the name of replacement(), which is declared later.
        { "() -> Swift.Int", HK_SWIFT_NAME_DEMANGLED_SUBSTRING, true, NOT_PREPARED },
        { "() -> Swift.Int", HK_SWIFT_NAME_DEMANGLED_SUBSTRING, false, HOOKED },
    };
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        target.method_name = names[i].name;
        target.name_kind = names[i].kind;
        target.require_unique = names[i].require_unique;
        const enum outcome outcome = try_target(&target, replacement);
        if (outcome != names[i].expected) {
            fprintf(stderr, "HookKit real Swift smoke: '%s' unique=%d outcome=%d error=%d\n",
                    names[i].name, names[i].require_unique, outcome,
                    hk_swift_last_error_code());
            return fail("hook by name");
        }
    }
    puts("HookKit real Swift smoke: PASS");
    return 0;
}
