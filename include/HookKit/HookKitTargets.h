#ifndef HOOKKIT_TARGETS_H
#define HOOKKIT_TARGETS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "HookKitBase.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    HK_TARGET_FUNCTION_SYMBOL = 0,
    HK_TARGET_FUNCTION_ADDRESS,
    HK_TARGET_OBJC_METHOD,
    HK_TARGET_MEMORY_PATCH,
    HK_TARGET_SWIFT_VTABLE,  // no plan accepts it; see HookKitSwift.h
} hk_target_kind_t;

// ---- Images ----

typedef enum {
    HK_IMAGE_ANY_LOADED = 0,
    HK_IMAGE_MAIN_EXECUTABLE,
    HK_IMAGE_EXACT_PATH,
    HK_IMAGE_EXACT_UUID,
    HK_IMAGE_EXACT_HEADER,
    HK_IMAGE_EXPLICIT_SET,
} hk_image_selector_kind_t;

typedef struct hk_image_selector {
    HK_STRUCT_HEADER;

    hk_image_selector_kind_t kind;

    const char *path;    // HK_IMAGE_EXACT_PATH
    uint8_t uuid[16];    // HK_IMAGE_EXACT_UUID
    const void *header;  // HK_IMAGE_EXACT_HEADER, a struct mach_header *
    const struct hk_image_selector *const *explicit_set;  // HK_IMAGE_EXPLICIT_SET, any of these
    size_t explicit_set_count;
} hk_image_selector_t;

// ---- HK_TARGET_FUNCTION_SYMBOL ----

typedef enum {
    HK_SYMBOL_NAME_C = 0,
    HK_SYMBOL_NAME_MACHO_EXACT,
    HK_SYMBOL_NAME_CXX_MANGLED,
    HK_SYMBOL_NAME_SWIFT_MANGLED,
} hk_symbol_name_convention_t;

typedef enum {
    HK_SYMBOL_VISIBILITY_ANY = 0,
    HK_SYMBOL_VISIBILITY_EXPORTED_ONLY,
    HK_SYMBOL_VISIBILITY_PRIVATE_ALLOWED,
} hk_symbol_visibility_t;

typedef enum {
    HK_SYMBOL_ALIAS_EXACT_ONLY = 0,
    HK_SYMBOL_ALIAS_FOLLOW,
} hk_symbol_alias_policy_t;

typedef struct {
    HK_STRUCT_HEADER;

    // HK_SYMBOL_NAME_C finds the name with or without a leading underscore,
    // HK_SYMBOL_NAME_MACHO_EXACT only as given.
    const char *name;
    hk_symbol_name_convention_t name_convention;
    hk_symbol_visibility_t visibility;  // not used

    // The image that defines the symbol. No engine can promise that, so anything
    // but HK_IMAGE_ANY_LOADED has no route.
    hk_image_selector_t defining_image;
    // The images whose imports of the symbol are redirected.
    hk_image_selector_t caller_image_scope;

    // Not used either.
    hk_symbol_alias_policy_t alias_policy;
    bool interior_address_permitted;
} hk_symbol_target_t;

// ---- HK_TARGET_FUNCTION_ADDRESS ----

typedef struct {
    HK_STRUCT_HEADER;

    uintptr_t address;

    hk_image_selector_t expected_image;
    bool expected_uuid_present;
    uint8_t expected_uuid[16];

    const uint8_t *expected_initial_bytes;  // optional
    size_t expected_initial_bytes_size;

    // Set it if `address` may be signed.
    bool may_strip_pac_or_thumb_state;
} hk_address_target_t;

// ---- HK_TARGET_OBJC_METHOD ----

typedef enum {
    HK_OBJC_INSTANCE_METHOD = 0,
    HK_OBJC_CLASS_METHOD,
} hk_objc_method_kind_t;

typedef enum {
    HK_OBJC_LOCAL_METHOD_ONLY = 0,
    HK_OBJC_ALLOW_INHERITED_OVERRIDE,
} hk_objc_inheritance_policy_t;

typedef enum {
    HK_AVAILABILITY_REQUIRED_NOW = 0,
    HK_AVAILABILITY_OPTIONAL_IF_PRESENT,
    HK_AVAILABILITY_DEFER_UNTIL_AVAILABLE,
} hk_availability_t;

typedef struct {
    HK_STRUCT_HEADER;

    void *cls;               // Class; NULL to use class_name
    const char *class_name;

    void *sel;               // SEL; NULL to use selector_name
    const char *selector_name;

    hk_objc_method_kind_t method_kind;
    hk_objc_inheritance_policy_t inheritance_policy;
    hk_availability_t availability;
} hk_objc_target_t;

// ---- HK_TARGET_MEMORY_PATCH ----

typedef enum {
    HK_MEMORY_KIND_CODE = 0,
    HK_MEMORY_KIND_DATA,
} hk_memory_target_kind_t;

typedef struct {
    HK_STRUCT_HEADER;

    uintptr_t address;
    bool address_is_image_relative;
    hk_image_selector_t base_image;  // what a relative address is relative to

    hk_bytes_view_t replacement_bytes;
    hk_bytes_view_t expected_bytes;  // required
    hk_bytes_view_t expected_mask;
    size_t size;

    hk_memory_target_kind_t kind;  // not used
} hk_memory_target_t;

// Which member is meant is hk_hook_spec_t.target_kind.
typedef union {
    hk_symbol_target_t symbol;
    hk_address_target_t address;
    hk_objc_target_t objc;
    hk_memory_target_t memory;
} hk_target_spec_t;

#ifdef __cplusplus
}
#endif

#endif // HOOKKIT_TARGETS_H
