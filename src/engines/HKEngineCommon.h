// What the built-in engines share: how they write, refuse, and report a code
// patch.

#ifndef HK_ENGINES_ENGINE_COMMON_H
#define HK_ENGINES_ENGINE_COMMON_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../core/HKEngineInternal.h"
#include "../core/HKImageScope.h"

// Capabilities every engine compiled into the framework repeats.
#define HK_BUILTIN_BACKEND \
    .backend_group = "HookKit", .display_name = "HookKit"
#define HK_CERTIFIED_64_BIT_IOS_15 \
    .certified_architectures = HK_ENGINE_ARCHITECTURE_64_BIT, \
    .minimum_ios_version = HK_ENGINE_IOS_VERSION(15, 0, 0)

// Offsets for refusals that are not one of an engine's own status codes.
#define HK_ENGINE_DIAG_IMAGE_SCOPE_BASE 100
#define HK_ENGINE_DIAG_NON_ATOMIC_PATCH 200

// Stores bytes over a target. NONE proves nothing was written; COMPLETE
// includes restoring the page's protection.
typedef hk_mutation_state_t (*hk_engine_write_fn)(void *ctx, uintptr_t address,
                                                  const uint8_t *data, size_t size);

// Fills the diagnostic and returns HK_PREPARE_FAILED.
hk_prepare_result_t hk_engine_refuse(hk_prepare_diag_t *diag, int64_t code,
                                     const char *message);

// True for a scope check that passed or had no catalog to check against;
// otherwise fills the diagnostic.
bool hk_engine_in_scope(hk_image_scope_status_t scope, hk_prepare_diag_t *diag);

// Whether `entry` lies in the image and build the target names.
bool hk_engine_check_address_target(const hk_image_catalog_t *catalog,
                                    const hk_address_target_t *target,
                                    uintptr_t entry, hk_prepare_diag_t *diag);

// A function entry is only patched with one aligned 4-byte store. A longer
// branch would let another thread enter the function half patched.
hk_prepare_result_t hk_engine_refuse_non_atomic(hk_prepare_diag_t *diag);

void hk_engine_record_entry_patch(hk_artifact_sink_t *sink, uintptr_t address,
                                  const uint8_t *original, size_t size,
                                  void *replacement, void *original_pointer,
                                  hk_mutation_state_t mutation);

#endif // HK_ENGINES_ENGINE_COMMON_H
