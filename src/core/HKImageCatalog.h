// Image catalog -- Milestone 5. The set of loaded Mach-O images HookKit
// resolves selectors and symbols against. Internal (callers pass
// hk_image_selector_t in specs; HookKit resolves them), not public API.
//
// Deliberate host/device split (this is the whole reason the file is shaped
// this way): the SELECTOR-MATCHING logic below is platform-agnostic and
// host-tested against synthetic entries. Populating from the live dyld image
// list is compiled only for Darwin; Linux tests populate through
// hk_image_catalog_add_entry instead.

#ifndef HK_CORE_IMAGE_CATALOG_H
#define HK_CORE_IMAGE_CATALOG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../../include/HookKit/HookKitTargets.h"  // hk_image_selector_t

// Recursive image selectors deeper than this are rejected rather than
// followed, so a self-referential tree cannot exhaust the stack.
#define HK_MAX_IMAGE_SELECTOR_DEPTH 32u

#ifdef __cplusplus
extern "C" {
#endif

// One catalog entry. `path` is a view into catalog-owned storage (stable
// until that image is dropped by a refresh, or the catalog is destroyed);
// `header` is a borrowed pointer (a mach_header* on device, any distinct
// sentinel in host tests).
typedef struct {
    const char *path;
    bool uuid_present;
    uint8_t uuid[16];
    const void *header;
    uintptr_t slide;
    bool is_main_executable;
} hk_image_entry_t;

typedef struct hk_image_catalog hk_image_catalog_t;

hk_image_catalog_t *hk_image_catalog_create(void);
void hk_image_catalog_destroy(hk_image_catalog_t *catalog);

// Copies `entry` into the catalog (deep-copying its path). `entry->path`
// need not outlive the call. Returns false on OOM. Bumps the generation.
bool hk_image_catalog_add_entry(hk_image_catalog_t *catalog,
                                const hk_image_entry_t *entry);

size_t hk_image_catalog_count(const hk_image_catalog_t *catalog);

// Monotonic counter bumped whenever the image set changes (spec
// ARCHITECTURE.md invariant #3: a resolution records the generation it was
// made at, and plan commit/retry revalidates against it. No current engine
// claims future-image reach, so automatic image delivery is intentionally not
// registered; the generation guard itself is live.
uint64_t hk_image_catalog_generation(const hk_image_catalog_t *catalog);

// Visits each entry matching `selector`, in catalog (index) order, exactly
// once -- even when an EXPLICIT_SET selector's sub-selectors overlap. If
// `visit` returns false, iteration stops early. Returns the number of
// entries visited. A NULL catalog/selector/visit visits nothing.
typedef bool (*hk_image_visit_fn)(void *ctx, size_t index,
                                  const hk_image_entry_t *entry);
size_t hk_image_catalog_match(const hk_image_catalog_t *catalog,
                              const hk_image_selector_t *selector,
                              hk_image_visit_fn visit, void *ctx);

// Makes the catalog hold exactly `live`. Unchanged images keep their order and
// path storage; new ones are appended in `live` order, with paths copied. An
// image whose header address was reused by a different image counts as new.
// Bumps the generation once if anything changed. False means out of memory,
// with the catalog unchanged. `out_added` is optional.
bool hk_image_catalog_reconcile(hk_image_catalog_t *catalog,
                                const hk_image_entry_t *live, size_t live_count,
                                size_t *out_added);

// Reconciles the catalog with dyld's current image list. The caller must
// serialize this with image loads/unloads and with catalog use. False means
// some image could not be read and was left out, or out of memory (catalog
// unchanged). On Linux it always returns false; use synthetic entries there.
bool hk_image_catalog_populate_from_dyld(hk_image_catalog_t *catalog,
                                         size_t *out_added);

#ifdef __cplusplus
}
#endif

#endif // HK_CORE_IMAGE_CATALOG_H
