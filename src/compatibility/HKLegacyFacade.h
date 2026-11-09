// Internal bridge used by the canonical HKSubstitutor facade. Single and
// batched calls share one plan lifecycle: apply_specs with count=1 for a
// single call.

#ifndef HK_LEGACY_FACADE3_H
#define HK_LEGACY_FACADE3_H

#include <stddef.h>

#include "../../include/HookKit/HookKit.h"
#include "../../include/HookKit/HookKitLegacyTypes.h"

#ifdef __cplusplus
extern "C" {
#endif

// Spec builders. `id_buf` receives the unique stable_hook_id (plans reject
// duplicate ids) and must stay alive until hk_plan_add_hook deep-copies it.
hookkit_status_t hk_legacy_build_objc_spec(void *dispatch_class, void *selector,
                                           void *replacement,
                                           void **out_original,
                                           char *id_buf, size_t id_cap,
                                           hk_hook_spec_t *out_spec);
hookkit_status_t hk_legacy_build_function_spec(void *function,
                                               void *replacement,
                                               void **out_original,
                                               char *id_buf, size_t id_cap,
                                               hk_hook_spec_t *out_spec);

// Apply N pre-built specs through ONE shared runtime/plan lifecycle.
// originals[i] is the caller's out_old_ptr slot (may be NULL). It is cleared
// before the attempt; an original may be published early at prepare and
// survives partial/unknown mutation.
// out_results[i] receives one hookkit_status_t per op. Returns the single
// result for count==1, otherwise HK_OK if all succeeded, HK_ERR_PARTIAL if
// some did, HK_ERR if none did.
hookkit_status_t hk_legacy_apply_specs(const hk_hook_spec_t *specs,
                                       void **const *originals,
                                       size_t count,
                                       hookkit_status_t *out_results,
                                       const char *backend_ids);

hookkit_status_t hk_legacy_hook_objc(void *dispatch_class, void *selector,
                                     void *replacement, void **out_original,
                                     const char *backend_ids);
hookkit_status_t hk_legacy_hook_function(void *function, void *replacement,
                                         void **out_original,
                                         const char *backend_ids);

#ifdef __cplusplus
}
#endif

#endif
