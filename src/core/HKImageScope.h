// Image-scope check: does a given address actually lie in the image a request
// says it should, and is that image the build the request expected?
//
// Every address-bearing target carries an image selector and optionally a
// UUID. This checks that the address lies in the selected image and that the
// image is the expected build.
//
// **A NULL or empty catalog means the check is SKIPPED, not failed**
// (HK_IMAGE_SCOPE_NO_CATALOG). The catalog is populated from dyld on device;
// a caller-provided context may not have one. Failing closed would reject
// every image-scoped hook where no catalog is available, while skipping is
// reported visibly in the status.

#ifndef HK_CORE_IMAGE_SCOPE_H
#define HK_CORE_IMAGE_SCOPE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../../include/HookKit/HookKitPlan.h"
#include "../../include/HookKit/HookKitTargets.h"
#include "HKImageCatalog.h"

#ifdef __cplusplus
extern "C" {
#endif

// True when this target kind carries a meaningful image selector. An absolute
// memory patch does not: there is no image for it to be checked against.
static inline bool hk_engine_target_has_image_scope(
    const hk_hook_spec_t *spec) {
    if (!spec) {
        return false;
    }
    switch (spec->target_kind) {
    case HK_TARGET_FUNCTION_ADDRESS:
    case HK_TARGET_FUNCTION_SYMBOL:
    case HK_TARGET_OBJC_METHOD:
    case HK_TARGET_SWIFT_VTABLE:
        return true;
    case HK_TARGET_MEMORY_PATCH:
        return spec->target.memory.address_is_image_relative;
    default:
        return false;
    }
}


typedef enum {
    // The address lies inside an image satisfying the selector and, when
    // requested, carrying the expected UUID.
    HK_IMAGE_SCOPE_OK = 0,
    // Nothing to check against. NOT a failure -- see the header.
    HK_IMAGE_SCOPE_NO_CATALOG,
    // The catalog holds no image matching the selector: the image the caller
    // named is not loaded.
    HK_IMAGE_SCOPE_NO_MATCH,
    // An image matched the selector, but none matching also carried the
    // expected UUID -- typically a different build of the same path.
    HK_IMAGE_SCOPE_UUID_MISMATCH,
    // The image is there and is the right build, but the address is not
    // inside it. This is the slide-change case.
    HK_IMAGE_SCOPE_ADDRESS_OUTSIDE,
    // A matching image's header could not be parsed far enough to bound it.
    // Distinct from ADDRESS_OUTSIDE because "cannot tell" is not "no".
    HK_IMAGE_SCOPE_UNREADABLE_IMAGE,
} hk_image_scope_status_t;

// Checks `address` against `selector` (+ `expected_uuid` when
// `expect_uuid` is true). `catalog` may be NULL.
//
// A selector matching several images is satisfied if ANY of them accepts the
// address -- the selector names a scope, not a single image, and the same path
// can legitimately be loaded more than once.
//
// Returns the FIRST fatal reason encountered across matching entries, in
// increasing order of how much was established: NO_MATCH (no image at all)
// then UUID_MISMATCH (image but wrong build) then ADDRESS_OUTSIDE (right
// build, wrong address). That ordering means the status always reports the
// furthest the check actually got, which is what a caller needs to act on.
hk_image_scope_status_t hk_image_scope_check(const hk_image_catalog_t *catalog,
                                             const hk_image_selector_t *selector,
                                             bool expect_uuid,
                                             const uint8_t expected_uuid[16],
                                             uintptr_t address);

// Identity, not containment: is the image whose mach header is at `header` one
// that `selector` names?
//
// This is a genuinely different question from hk_image_scope_check, and the
// distinction is worth stating because conflating them is the obvious mistake.
// An engine that operates on a whole image (the rebind engine rewrites the
// IMPORTER's slots) needs to know whether THAT image is in scope. Asking
// "is the header address inside a matching image" looks equivalent and is not
// reliably so -- it assumes the header lies within the image's own segment
// span, which holds for a real Mach-O (__TEXT maps fileoff 0 at the image
// base) but is not something the check can verify, and a synthetic or unusual
// image can violate it. Comparing header pointers asks the question directly.
//
// Same catalog policy: NULL/empty catalog reports NO_CATALOG, a skip.
// Never returns ADDRESS_OUTSIDE or UNREADABLE_IMAGE -- no span is computed.
hk_image_scope_status_t hk_image_scope_check_header(const hk_image_catalog_t *catalog,
                                                    const hk_image_selector_t *selector,
                                                    bool expect_uuid,
                                                    const uint8_t expected_uuid[16],
                                                    const void *header);

// A short, stable description for a status, for engine diagnostics. Static
// storage; never NULL.
const char *hk_image_scope_describe(hk_image_scope_status_t status);

#ifdef __cplusplus
}
#endif

#endif // HK_CORE_IMAGE_SCOPE_H
