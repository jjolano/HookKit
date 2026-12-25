#include "HKPlatformProviders.h"

#if defined(HK_ARM64_PROVIDERS)

#include "../../vendor/dobby/dobby.h"
#include "HKPreflight.h"

static bool dobby_validate(void *ctx, uintptr_t target, void *replacement,
                           hk_prepare_diag_t *out_diag) {
    (void)ctx;
    out_diag->error_code = hk_preflight_fixed_window(
        target, (uintptr_t)replacement, hk_provider_dobby.inspected_window);
    if (out_diag->error_code == 0) {
        return true;
    }
    out_diag->error_message = "Dobby preflight refused the target";
    return false;
}

static int dobby_hook(void *ctx, void *target, void *replacement, void **out_original) {
    (void)ctx;
    return DobbyHook(target, replacement, out_original);
}

const hk_provider_calls_t hk_platform_dobby = {
    .validate = dobby_validate,
    .hook = dobby_hook,
};

#endif
