#include "HKHookSpec.h"

#include <stdlib.h>
#include <string.h>

#include "../internal/HKPointerAuth.h"
#include "HKImageCatalog.h"

struct hk_spec_block {
    struct hk_spec_block *next;
    _Alignas(max_align_t) unsigned char data[];
};

static void *spec_alloc(hk_owned_spec_t *owned, size_t size) {
    if (size > SIZE_MAX - sizeof(struct hk_spec_block)) {
        return NULL;
    }
    struct hk_spec_block *block = malloc(sizeof(*block) + size);
    if (!block) {
        return NULL;
    }
    block->next = owned->blocks;
    owned->blocks = block;
    return block->data;
}

static hk_status_t copy_string(hk_owned_spec_t *owned, const char **string) {
    if (!*string) {
        return HK_STATUS_OK;
    }
    const size_t size = strlen(*string) + 1;
    char *copy = spec_alloc(owned, size);
    if (!copy) {
        return HK_STATUS_OUT_OF_MEMORY;
    }
    *string = memcpy(copy, *string, size);
    return HK_STATUS_OK;
}

static hk_status_t copy_bytes(hk_owned_spec_t *owned, const uint8_t **data,
                              size_t *size) {
    if (!*data || *size == 0) {
        *data = NULL;
        *size = 0;
        return HK_STATUS_OK;
    }
    uint8_t *copy = spec_alloc(owned, *size);
    if (!copy) {
        return HK_STATUS_OUT_OF_MEMORY;
    }
    *data = memcpy(copy, *data, *size);
    return HK_STATUS_OK;
}

// The depth limit makes a selector that contains itself an invalid argument.
static hk_status_t copy_selector(hk_owned_spec_t *owned,
                                 hk_image_selector_t *selector, unsigned depth) {
    if (depth > HK_MAX_IMAGE_SELECTOR_DEPTH) {
        return HK_STATUS_INVALID_ARGUMENT;
    }
    selector->struct_size = sizeof(*selector);
    selector->struct_version = HK_ABI_VERSION_3_0;
    hk_status_t status = copy_string(owned, &selector->path);
    if (status != HK_STATUS_OK) {
        return status;
    }

    const hk_image_selector_t *const *members = selector->explicit_set;
    const size_t count = selector->kind == HK_IMAGE_EXPLICIT_SET
        ? selector->explicit_set_count : 0;
    selector->explicit_set = NULL;
    selector->explicit_set_count = count;
    if (count == 0) {
        return HK_STATUS_OK;
    }
    if (!members || count > SIZE_MAX / sizeof(hk_image_selector_t)) {
        return HK_STATUS_INVALID_ARGUMENT;
    }
    hk_image_selector_t *copies = spec_alloc(owned, count * sizeof(*copies));
    const hk_image_selector_t **views = spec_alloc(owned, count * sizeof(*views));
    if (!copies || !views) {
        return HK_STATUS_OUT_OF_MEMORY;
    }
    for (size_t i = 0; i < count; i++) {
        if (!members[i]) {
            return HK_STATUS_INVALID_ARGUMENT;
        }
        copies[i] = *members[i];
        views[i] = &copies[i];
        status = copy_selector(owned, &copies[i], depth + 1);
        if (status != HK_STATUS_OK) {
            return status;
        }
    }
    selector->explicit_set = views;
    return HK_STATUS_OK;
}

#define TRY(expression) do { \
        hk_status_t try_status = (expression); \
        if (try_status != HK_STATUS_OK) return try_status; \
    } while (0)

static hk_status_t copy_target(hk_owned_spec_t *owned) {
    switch (owned->spec.target_kind) {
    case HK_TARGET_FUNCTION_SYMBOL: {
        hk_symbol_target_t *symbol = &owned->spec.target.symbol;
        symbol->struct_size = sizeof(*symbol);
        symbol->struct_version = HK_ABI_VERSION_3_0;
        TRY(copy_string(owned, &symbol->name));
        TRY(copy_selector(owned, &symbol->defining_image, 0));
        return copy_selector(owned, &symbol->caller_image_scope, 0);
    }
    case HK_TARGET_FUNCTION_ADDRESS: {
        hk_address_target_t *address = &owned->spec.target.address;
        address->struct_size = sizeof(*address);
        address->struct_version = HK_ABI_VERSION_3_0;
        TRY(copy_selector(owned, &address->expected_image, 0));
        return copy_bytes(owned, &address->expected_initial_bytes,
                          &address->expected_initial_bytes_size);
    }
    case HK_TARGET_OBJC_METHOD: {
        hk_objc_target_t *objc = &owned->spec.target.objc;
        objc->struct_size = sizeof(*objc);
        objc->struct_version = HK_ABI_VERSION_3_0;
        TRY(copy_string(owned, &objc->class_name));
        return copy_string(owned, &objc->selector_name);
    }
    case HK_TARGET_MEMORY_PATCH: {
        hk_memory_target_t *memory = &owned->spec.target.memory;
        memory->struct_size = sizeof(*memory);
        memory->struct_version = HK_ABI_VERSION_3_0;
        if (memory->address_is_image_relative) {
            TRY(copy_selector(owned, &memory->base_image, 0));
        } else {
            // The contract says not to read it, so it may be garbage.
            memset(&memory->base_image, 0, sizeof(memory->base_image));
        }
        TRY(copy_bytes(owned, &memory->replacement_bytes.data,
                       &memory->replacement_bytes.size));
        TRY(copy_bytes(owned, &memory->expected_bytes.data,
                       &memory->expected_bytes.size));
        return copy_bytes(owned, &memory->expected_mask.data,
                          &memory->expected_mask.size);
    }
    case HK_TARGET_SWIFT_VTABLE:
    default:
        return HK_STATUS_UNAVAILABLE;
    }
}

hk_status_t hk_owned_spec_copy(const hk_hook_spec_t *source, hk_owned_spec_t *out) {
    out->spec = *source;
    out->blocks = NULL;
    out->spec.struct_size = sizeof(out->spec);
    out->spec.struct_version = HK_ABI_VERSION_3_0;
    TRY(copy_string(out, &out->spec.stable_hook_id));
    TRY(copy_target(out));
    if (source->commit_after_count > 0) {
        const size_t size = source->commit_after_count * sizeof(*source->commit_after);
        void *hooks = spec_alloc(out, size);
        if (!hooks) {
            return HK_STATUS_OUT_OF_MEMORY;
        }
        out->spec.commit_after = memcpy(hooks, source->commit_after, size);
    }
    return HK_STATUS_OK;
}

void hk_owned_spec_free(hk_owned_spec_t *owned) {
    while (owned->blocks) {
        struct hk_spec_block *next = owned->blocks->next;
        free(owned->blocks);
        owned->blocks = next;
    }
}

hk_availability_t hk_spec_availability(const hk_hook_spec_t *spec) {
    return spec->target_kind == HK_TARGET_OBJC_METHOD
        ? spec->target.objc.availability : spec->availability;
}

bool hk_spec_has_image_scope(const hk_hook_spec_t *spec) {
    return spec->target_kind != HK_TARGET_MEMORY_PATCH ||
           spec->target.memory.address_is_image_relative;
}

uintptr_t hk_address_target_entry(const hk_address_target_t *target) {
    return target->may_strip_pac_or_thumb_state
        ? hk_pac_strip_code(target->address) : target->address;
}
