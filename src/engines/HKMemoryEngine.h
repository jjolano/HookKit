// Memory-patch engine: writes a byte sequence over a region that must already
// hold what the caller says it holds.

#ifndef HK_ENGINES_MEMORY_H
#define HK_ENGINES_MEMORY_H

#include "HKEngineCommon.h"

#define HK_MEMPATCH_MAX 256u

// Reported to callers as error codes.
typedef enum {
    HK_MEMPATCH_OK = 0,
    HK_MEMPATCH_INVALID_ARGUMENT,
    HK_MEMPATCH_TOO_LARGE,
    HK_MEMPATCH_PRECONDITION_FAILED,
} hk_mempatch_status_t;

typedef struct {
    uintptr_t address;
    size_t size;
    uint8_t original[HK_MEMPATCH_MAX];
} hk_mempatch_plan_t;

// Captures the region and compares it with `expected`, which must span it.
// `mask` (optional, same length) selects the bits compared; it does not limit
// what commit writes.
hk_mempatch_status_t hk_mempatch_prepare(uintptr_t address, size_t size,
                                         hk_bytes_view_t expected,
                                         hk_bytes_view_t mask,
                                         hk_mempatch_plan_t *out_plan);

bool hk_mempatch_revalidate(const hk_mempatch_plan_t *plan);

// NONE when the region changed or `replacement` does not span it exactly.
hk_mutation_state_t hk_mempatch_commit(const hk_mempatch_plan_t *plan,
                                       hk_bytes_view_t replacement,
                                       hk_engine_write_fn write, void *write_ctx,
                                       hk_artifact_sink_t *sink);

typedef struct {
    uintptr_t image_base;  // where image-relative targets are relative to
    hk_engine_write_fn write;
    void *write_ctx;
    const hk_image_catalog_t *catalog;  // optional; enforces base_image
} hk_memory_engine_ctx_t;

extern const hk_engine_vtable_t hk_memory_engine;

#endif // HK_ENGINES_MEMORY_H
