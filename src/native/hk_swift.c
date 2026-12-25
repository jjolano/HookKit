#define _GNU_SOURCE  // dladdr, on glibc
#include "hk_swift.h"

#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../internal/HKPointerAuth.h"

static int g_last_error;

int hk_swift_last_error(void) {
    return g_last_error;
}

static bool fail(int error) {
    g_last_error = error;
    return false;
}

typedef struct {
    void **slots;
    const uint32_t *methods;
    uint32_t count;
} vtable_t;

static const uint32_t *method_at(const vtable_t *vtable, uint32_t index) {
    return vtable->methods + (size_t)index * (HK_SWIFT_METHOD_DESC_SIZE / sizeof(uint32_t));
}

static bool find_vtable(Class cls, vtable_t *out) {
    g_last_error = 0;
    const char *metadata = (const char *)cls;
    if (!hk_native_range_readable(metadata, HK_SWIFT_METADATA_DESCRIPTION_OFFSET +
                                                sizeof(uintptr_t))) {
        return fail(HK_SWIFT_ERR_UNREADABLE);
    }
    const uintptr_t data = *(const uintptr_t *)(metadata + HK_SWIFT_METADATA_DATA_OFFSET);
    const uintptr_t description =
        *(const uintptr_t *)(metadata + HK_SWIFT_METADATA_DESCRIPTION_OFFSET);
    if ((data & HK_SWIFT_METADATA_IS_SWIFT_BIT) == 0 || description == 0) {
        return fail(HK_SWIFT_ERR_NOT_SWIFT);
    }
    const char *descriptor = (const char *)hk_pac_strip_key(description, HK_PAC_KEY_DA);
    if (!hk_native_range_readable(descriptor, HK_SWIFT_DESC_METHODS)) {
        return fail(HK_SWIFT_ERR_UNREADABLE);
    }
    const uint32_t flags = *(const uint32_t *)descriptor;
    if ((flags & HK_SWIFT_DESC_KIND_MASK) != HK_SWIFT_DESC_KIND_CLASS) {
        return fail(HK_SWIFT_ERR_NOT_CLASS_DESCRIPTOR);
    }
    if ((flags & HK_SWIFT_DESC_CLASS_HAS_VTABLE) == 0) {
        return fail(HK_SWIFT_ERR_NO_VTABLE);
    }
    if ((flags & (HK_SWIFT_DESC_IS_GENERIC | HK_SWIFT_DESC_METADATA_INIT_MASK |
                  HK_SWIFT_DESC_CLASS_HAS_RESILIENT_SUPERCLASS)) != 0) {
        return fail(HK_SWIFT_ERR_UNSUPPORTED_LAYOUT);
    }
    const uint32_t offset = *(const uint32_t *)(descriptor + HK_SWIFT_DESC_VTABLE_OFFSET);
    *out = (vtable_t){
        .slots = (void **)(metadata + (size_t)offset * sizeof(void *)),
        .methods = (const uint32_t *)(descriptor + HK_SWIFT_DESC_METHODS),
        .count = *(const uint32_t *)(descriptor + HK_SWIFT_DESC_VTABLE_SIZE),
    };
    if (out->count > 0 &&
        (!hk_native_range_readable(out->slots, (size_t)out->count * sizeof(void *)) ||
         !hk_native_range_readable(out->methods,
                                   (size_t)out->count * HK_SWIFT_METHOD_DESC_SIZE))) {
        return fail(HK_SWIFT_ERR_UNREADABLE);
    }
    return true;
}

// ---- Lookup by name ----

// swift_demangle in the Swift runtime, which only a process using Swift has.
// Given a NULL buffer it returns a malloc'd string, or NULL.
typedef char *(*hk_swift_demangle_fn)(const char *name, size_t length, char *buffer,
                                      size_t *buffer_size, uint32_t flags);
static hk_swift_demangle_fn hk_swift_demangle;

static bool load_demangler(void) {
#if defined(__APPLE__)
    if (!hk_swift_demangle) {
        hk_swift_demangle =
            (hk_swift_demangle_fn)dlsym(RTLD_DEFAULT, "swift_demangle");
    }
#endif
    return hk_swift_demangle != NULL;
}

// The symbol name of a method's implementation, or NULL.
static const char *method_symbol(const uint32_t *method) {
    const char *field = (const char *)method + HK_SWIFT_METHOD_IMPL_OFFSET;
    Dl_info info;
    return dladdr(field + *(const int32_t *)field, &info) ? info.dli_sname : NULL;
}

static bool method_matches(const uint32_t *method, const char *name,
                           hk_swift_name_kind_t kind) {
    const char *symbol = method_symbol(method);
    if (!symbol) {
        return false;
    }
    if (kind == HK_SWIFT_NAME_MANGLED_EXACT) {
        return strcmp(symbol, name) == 0;
    }
    char *demangled = hk_swift_demangle(symbol, strlen(symbol), NULL, NULL, 0);
    const bool found = demangled && strstr(demangled, name);
    free(demangled);
    return found;
}

bool hk_swift_find_slot(Class cls, const char *name, hk_swift_name_kind_t kind,
                        bool require_unique, uint32_t *out_index) {
    vtable_t vtable;
    if (!cls || !name || !name[0]) {
        return fail(HK_SWIFT_ERR_ARG);
    }
    if (!find_vtable(cls, &vtable)) {
        return false;
    }
    if (kind == HK_SWIFT_NAME_DEMANGLED_SUBSTRING && !load_demangler()) {
        return fail(HK_SWIFT_ERR_UNSUPPORTED);
    }
    // dladdr leaves the underscore out.
    if (kind == HK_SWIFT_NAME_MANGLED_EXACT && strncmp(name, "_$s", 3) == 0) {
        name++;
    }
    uint32_t matches = 0;
    for (uint32_t i = 0; i < vtable.count; i++) {
        const uint32_t *method = method_at(&vtable, i);
        if ((*method & HK_SWIFT_METHOD_IS_ASYNC) != 0 ||
            !method_matches(method, name, kind)) {
            continue;
        }
        if (++matches == 1) {
            *out_index = i;
            if (!require_unique) {
                break;
            }
            continue;
        }
        if (matches == 2) {
            fprintf(stderr, "[HookKit] '%s' matches several methods:\n  slot %u: %s\n",
                    name, *out_index, method_symbol(method_at(&vtable, *out_index)));
        }
        fprintf(stderr, "  slot %u: %s\n", i, method_symbol(method));
    }
    return matches == 1 || fail(matches ? HK_SWIFT_ERR_AMBIGUOUS : HK_SWIFT_ERR_NOT_FOUND);
}

// ---- Replacing a slot ----

bool hk_swift_prepare_slot(Class cls, uint32_t index, hk_swift_slot_plan_t *out_plan) {
    vtable_t vtable;
    *out_plan = (hk_swift_slot_plan_t){0};
    if (!find_vtable(cls, &vtable)) {
        return false;
    }
    if (index >= vtable.count) {
        return fail(HK_SWIFT_ERR_INVALID_INDEX);
    }
    // Async methods, initializers and type methods are signed differently.
    const uint32_t flags = *method_at(&vtable, index);
    if ((flags & (HK_SWIFT_METHOD_IS_ASYNC | HK_SWIFT_METHOD_KIND_MASK)) != 0 ||
        (flags & HK_SWIFT_METHOD_IS_INSTANCE) == 0) {
        return fail(HK_SWIFT_ERR_UNSUPPORTED_LAYOUT);
    }
    void **slot = vtable.slots + index;
    const uintptr_t discriminator =
        hk_pac_blend((uintptr_t)slot, flags >> HK_SWIFT_METHOD_EXTRA_SHIFT);
    const uintptr_t value = (uintptr_t)*slot;
    if (hk_pac_sign_key(hk_pac_strip_code(value), HK_PAC_KEY_IA, discriminator) != value) {
        return fail(HK_SWIFT_ERR_PAC_MISMATCH);
    }
    *out_plan = (hk_swift_slot_plan_t){
        .slot = slot,
        .original = (void *)value,
        .discriminator = discriminator,
        .prepared = true,
    };
    return true;
}

bool hk_swift_commit_slot(hk_swift_slot_plan_t *plan, void *replacement,
                          void **out_original) {
    g_last_error = 0;
    if (!plan->prepared) {
        return fail(HK_SWIFT_ERR_ARG);
    }
    if (!hk_native_range_readable(plan->slot, sizeof(void *))) {
        return fail(HK_SWIFT_ERR_UNREADABLE);
    }
    if (*plan->slot != plan->original) {
        return fail(HK_SWIFT_ERR_STALE);
    }
    if (out_original) {
        *out_original = (void *)hk_pac_make_callable((uintptr_t)plan->original);
    }
    const uintptr_t value = hk_pac_sign_key(hk_pac_strip_code((uintptr_t)replacement),
                                            HK_PAC_KEY_IA, plan->discriminator);
    const hk_mutation_state_t mutation =
        hk_native_patch_pointer(plan->slot, (void *)value);
    plan->prepared = mutation == HK_MUTATION_NONE;
    return mutation == HK_MUTATION_COMPLETE || fail(HK_SWIFT_ERR_WRITE);
}
