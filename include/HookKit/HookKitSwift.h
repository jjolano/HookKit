// Hooks a method of a Swift class by replacing its vtable entry, on arm64 and
// arm64e. Not a target kind, because methods are named in ways nothing else is.
//
// Only calls through the vtable are affected. Final methods, static ones and those
// in extensions have no entry, calls through a protocol use a witness table, and
// the compiler makes some calls direct. HookKitResolver.h helps with those.
// Generic classes and those with a resilient superclass are not supported.

#ifndef HOOKKIT_SWIFT_H
#define HOOKKIT_SWIFT_H

#include "HookKitBase.h"
#include "HookKitTargets.h"
#include "HookKitResults.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    // The whole symbol name, with or without the leading underscore: $s... or
    // _$s... May change with the compiler.
    HK_SWIFT_NAME_MANGLED_EXACT = 0,
    // Part of the demangled name, such as "MyClass.doThing". Needs the Swift
    // runtime's demangler in the process.
    HK_SWIFT_NAME_DEMANGLED_SUBSTRING,
    HK_SWIFT_NAME_SLOT_INDEX,
} hk_swift_name_kind_t;

typedef struct {
    HK_STRUCT_HEADER;

    // The class, or NULL to use class_name. Generic and local classes may have no
    // name to be looked up by.
    void *metadata;
    const char *class_name;

    // What method_name is, or that slot_index is used instead.
    hk_swift_name_kind_t name_kind;
    const char *method_name;
    // Counts the methods the class itself declares, in order.
    uint32_t slot_index;

    // Refuses a name that matches several methods, and prints them to stderr. When
    // false, the one with the lowest slot index is hooked. hk_swift_target_init
    // sets it; a zeroed target does not have it.
    bool require_unique;

    // Not used. A class or method that is absent is HK_STATUS_UNAVAILABLE, and
    // nothing tries again later.
    hk_availability_t availability;
} hk_swift_target_t;

static inline hk_swift_target_t hk_swift_target_init(void) {
    hk_swift_target_t t;
    t.struct_size = sizeof(t);
    t.struct_version = HK_ABI_VERSION_3_0;
    t.metadata = 0;
    t.class_name = 0;
    t.name_kind = HK_SWIFT_NAME_MANGLED_EXACT;
    t.method_name = 0;
    t.slot_index = 0;
    t.require_unique = true;
    t.availability = HK_AVAILABILITY_REQUIRED_NOW;
    return t;
}

// Preparing finds the entry and checks it; committing checks again that it has not
// changed, then writes it. `replacement` is called as the method would be, with
// the Swift calling convention.
typedef struct hk_swift_plan hk_swift_plan_t;

hk_status_t hk_swift_prepare(const hk_swift_target_t *target,
                             hk_swift_plan_t **out_plan);
hk_status_t hk_swift_commit(hk_swift_plan_t *plan, void *replacement,
                            void **out_original);
void hk_swift_plan_release(hk_swift_plan_t *plan);

hk_status_t hk_swift_hook(const hk_swift_target_t *target, void *replacement,
                          void **out_original);

// More about the last failure in the process, whichever thread it was on.
int hk_swift_last_error_code(void);

#ifdef __cplusplus
}
#endif

#endif // HOOKKIT_SWIFT_H
