// Rebind engine: points an image's import slots for a symbol at the
// replacement. Reaches every call that goes through a slot, which leaves out
// calls inside the image that defines the symbol.

#ifndef HK_ENGINES_REBIND_H
#define HK_ENGINES_REBIND_H

#include "../core/HKEngineInternal.h"
#include "../core/HKImageCatalog.h"
#include "HKRebindUses.h"

typedef struct {
    hk_import_use_t use;
    uint64_t original;           // the slot's value as found, PAC included
    uint64_t callable_original;  // what it points at, without the addend
} hk_rebind_site_t;

typedef struct {
    // Slots for one symbol normally all lead to the same function. When they do
    // not, there is no single original to give the caller.
    bool originals_agree;
    uint64_t original;
    size_t count;
    hk_rebind_site_t sites[];
} hk_rebind_plan_t;

// Reads every slot and checks that it holds what its metadata says it should.
// NOT_FOUND for an empty list. Free the plan with free().
hk_rebind_status_t hk_rebind_capture(const hk_import_use_list_t *uses,
                                     hk_rebind_plan_t **out_plan);

bool hk_rebind_revalidate(const hk_rebind_plan_t *plan,
                          const hk_predecessor_t *expected);

// Stores one 8-byte slot. The result means what hk_engine_write_fn's does.
typedef hk_mutation_state_t (*hk_rebind_write_fn)(void *ctx, uintptr_t address,
                                                  uint64_t value);

// Checks each slot again right before its write. NONE only if no slot was
// written; PARTIAL once some were and a later one was refused.
hk_mutation_state_t hk_rebind_commit(const hk_rebind_plan_t *plan, void *replacement,
                                     hk_rebind_write_fn write, void *write_ctx,
                                     hk_artifact_sink_t *sink);

bool hk_rebind_verify(const hk_rebind_plan_t *plan, void *replacement);

typedef struct {
    // Holds the images whose slots may be rebound.
    const hk_image_catalog_t *catalog;
    hk_rebind_write_fn write;
    void *write_ctx;
} hk_rebind_engine_ctx_t;

extern const hk_engine_vtable_t hk_rebind_engine;

#endif // HK_ENGINES_REBIND_H
