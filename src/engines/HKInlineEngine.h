// Terminal inline engine: overwrites a function's entry with a branch to the
// replacement. Nothing is relocated or allocated, so there is no original.

#ifndef HK_ENGINES_INLINE_H
#define HK_ENGINES_INLINE_H

#include "HKEngineCommon.h"

// Reported to callers as error codes.
typedef enum {
    HK_INLINE_OK = 0,
    HK_INLINE_INVALID_ARGUMENT = 1,
    HK_INLINE_MISALIGNED = 2,
    // The entry is BRK/HLT/UDF. The shared cache builds private-API stubs this way.
    HK_INLINE_TRAP_STUB = 4,
    HK_INLINE_PRECONDITION_FAILED = 5,
    HK_INLINE_NON_ATOMIC = HK_ENGINE_DIAG_NON_ATOMIC_PATCH,
} hk_inline_status_t;

typedef struct {
    uintptr_t address;
    uintptr_t replacement;
    uint32_t original;
    uint32_t patch;
} hk_inline_plan_t;

// Encodes the branch and captures what it replaces. `expected` optionally pins
// the entry's bytes; only those the patch would overwrite are compared.
hk_inline_status_t hk_inline_prepare(uintptr_t target, uintptr_t replacement,
                                     const uint8_t *expected, size_t expected_size,
                                     hk_inline_plan_t *out_plan);

bool hk_inline_revalidate(const hk_inline_plan_t *plan);

hk_mutation_state_t hk_inline_commit(const hk_inline_plan_t *plan,
                                     hk_engine_write_fn write, void *write_ctx,
                                     hk_artifact_sink_t *sink);

typedef struct {
    hk_engine_write_fn write;
    void *write_ctx;
    const hk_image_catalog_t *catalog;  // optional; enforces expected_image/_uuid
} hk_inline_engine_ctx_t;

extern const hk_engine_vtable_t hk_inline_engine;

#endif // HK_ENGINES_INLINE_H
