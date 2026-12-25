#include "HKPlatformProviders.h"

#include <dlfcn.h>

#include "HKPreflight.h"
#include "HKProviderLibrary.h"

// Entry points of vendor/gum/hkgum.c.
static struct {
    int (*hook)(void *target, void *replacement, void **out_original);
    void (*begin)(void);
    void (*end)(void);
} g_gum;

#define GUM_PATH "/usr/lib/HKGum.dylib"

static bool gum_is_installed(void) {
    return hk_library_file_exports(GUM_PATH, "hkgum_hook_function");
}

static bool gum_bind(void *handle) {
    __typeof__(g_gum) gum = {
        .hook = (int (*)(void *, void *, void **))dlsym(handle, "hkgum_hook_function"),
        .begin = (void (*)(void))dlsym(handle, "hkgum_begin_transaction"),
        .end = (void (*)(void))dlsym(handle, "hkgum_end_transaction"),
    };
    if (!gum.hook || !gum.begin || !gum.end) {
        return false;
    }
    g_gum = gum;
    return true;
}

static hk_provider_library_t g_library = {
    .paths = { GUM_PATH },
    .is_installed = gum_is_installed,
    .bind = gum_bind,
    .lock = PTHREAD_MUTEX_INITIALIZER,
};

static bool gum_available(void *ctx) {
    (void)ctx;
    return hk_provider_library_available(&g_library);
}

static bool gum_validate(void *ctx, uintptr_t target, void *replacement,
                         hk_prepare_diag_t *out_diag) {
    (void)ctx;
    out_diag->error_code = hk_preflight_entry(target, (uintptr_t)replacement);
    if (out_diag->error_code == 0) {
        return true;
    }
    out_diag->error_message = "Gum preflight refused the target";
    return false;
}

static bool gum_activate(void *ctx, hk_prepare_diag_t *out_diag) {
    (void)ctx;
    if (hk_provider_library_load(&g_library, &out_diag->observed_effects)) {
        return true;
    }
    out_diag->error_message =
        "HKGum.dylib is unavailable or has an incomplete wrapper ABI";
    return false;
}

static int gum_hook(void *ctx, void *target, void *replacement, void **out_original) {
    (void)ctx;
    pthread_mutex_lock(&g_library.lock);
    g_gum.begin();
    const int result = g_gum.hook(target, replacement, out_original);
    g_gum.end();
    pthread_mutex_unlock(&g_library.lock);
    return result;
}

const hk_provider_calls_t hk_platform_gum = {
    .available = gum_available,
    .validate = gum_validate,
    .activate = gum_activate,
    .hook = gum_hook,
};
