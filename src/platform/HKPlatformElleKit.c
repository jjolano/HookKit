#include "HKPlatformProviders.h"

#include <dlfcn.h>

#include "../../vendor/libhooker/libhooker.h"
#include "HKPreflight.h"
#include "HKProviderLibrary.h"

static int (*g_hook_functions)(const struct LHFunctionHook *hooks, int count);

#define ELLEKIT_PATH   "/usr/lib/libellekit.dylib"
#define LIBHOOKER_PATH "/usr/lib/libhooker.dylib"

static bool ellekit_is_installed(void) {
    return hk_library_file_exports(ELLEKIT_PATH, "LHHookFunctions") ||
           hk_library_file_exports(LIBHOOKER_PATH, "LHHookFunctions");
}

static bool ellekit_bind(void *handle) {
    void *hook_functions = dlsym(handle, "LHHookFunctions");
    // libhooker exports the first name too, but only ElleKit this one.
    if (!hook_functions || !dlsym(handle, "EKHookFunction")) {
        return false;
    }
    g_hook_functions = (int (*)(const struct LHFunctionHook *, int))hook_functions;
    return true;
}

static hk_provider_library_t g_library = {
    .paths = { ELLEKIT_PATH, LIBHOOKER_PATH },
    .is_installed = ellekit_is_installed,
    .bind = ellekit_bind,
    .lock = PTHREAD_MUTEX_INITIALIZER,
};

bool hk_platform_ellekit_installed(void) {
    return hk_provider_library_available(&g_library);
}

static bool ellekit_available(void *ctx) {
    (void)ctx;
    return hk_platform_ellekit_installed();
}

static bool ellekit_validate(void *ctx, uintptr_t target, void *replacement,
                             hk_prepare_diag_t *out_diag) {
    (void)ctx;
    out_diag->error_code = hk_preflight_entry(target, (uintptr_t)replacement);
    if (out_diag->error_code == 0) {
        return true;
    }
    out_diag->error_message = "ElleKit preflight refused the target";
    return false;
}

static bool ellekit_activate(void *ctx, hk_prepare_diag_t *out_diag) {
    (void)ctx;
    if (hk_provider_library_load(&g_library, &out_diag->observed_effects)) {
        return true;
    }
    out_diag->error_message = "ElleKit is unavailable or lacks its marker/libhooker ABI";
    return false;
}

static int ellekit_hook(void *ctx, void *target, void *replacement,
                        void **out_original) {
    (void)ctx;
    const struct LHFunctionHook hook = {
        .function = target,
        .replacement = replacement,
        .oldptr = out_original,
    };
    pthread_mutex_lock(&g_library.lock);
    const int result = g_hook_functions(&hook, 1);
    pthread_mutex_unlock(&g_library.lock);
    return result;
}

const hk_provider_calls_t hk_platform_ellekit = {
    .available = ellekit_available,
    .validate = ellekit_validate,
    .activate = ellekit_activate,
    .hook = ellekit_hook,
};
