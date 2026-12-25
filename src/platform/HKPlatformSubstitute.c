// Substitute and Cydia Substrate. Both export MSHookFunction, and so do the
// shims other substrates install under Substrate's name.

#include "HKPlatformProviders.h"

#include <dlfcn.h>
#include <errno.h>
#include <mach/mach.h>
#include <string.h>

#include "../../vendor/substitute/substitute.h"
#include "HKProviderLibrary.h"

typedef int (*substitute_hook_fn)(const struct substitute_function_hook *, size_t,
                                  struct substitute_function_hook_record **, int);
typedef void (*ms_hook_fn)(void *, void *, void **);

static substitute_hook_fn g_substitute_hook;
static ms_hook_fn g_ms_hook;

#define SUBSTITUTE_PATH "/usr/lib/libsubstitute.0.dylib"
#define SUBSTRATE_PATH  "/Library/Frameworks/CydiaSubstrate.framework/CydiaSubstrate"

static bool substitute_is_installed(void) {
    return hk_library_file_exports(SUBSTITUTE_PATH, "substitute_hook_functions") ||
           hk_library_file_exports(SUBSTITUTE_PATH, "SubHookFunction") ||
           (hk_library_file_exports(SUBSTRATE_PATH, "MSHookFunction") &&
            !hk_library_file_exports(SUBSTRATE_PATH, "LHHookFunctions") &&
            !hk_platform_ellekit_installed());
}

static bool substitute_bind(void *handle) {
    g_substitute_hook = (substitute_hook_fn)dlsym(handle, "substitute_hook_functions");
    g_ms_hook = (ms_hook_fn)dlsym(handle, "MSHookFunction");
    if (!g_ms_hook) {
        g_ms_hook = (ms_hook_fn)dlsym(handle, "SubHookFunction");
    }
    return g_substitute_hook || g_ms_hook;
}

static hk_provider_library_t g_library = {
    .paths = { SUBSTITUTE_PATH, SUBSTRATE_PATH },
    .is_installed = substitute_is_installed,
    .bind = substitute_bind,
    .search_process = true,
    .lock = PTHREAD_MUTEX_INITIALIZER,
};

static bool process_exports_from_substitute(const char *name) {
    Dl_info info;
    void *symbol = dlsym(RTLD_DEFAULT, name);
    return symbol && dladdr(symbol, &info) && info.dli_fname &&
           (strstr(info.dli_fname, "substitute") ||
            strstr(info.dli_fname, "CydiaSubstrate")) &&
           !strstr(info.dli_fname, "ellekit") && !strstr(info.dli_fname, "hooker");
}

static bool substitute_available(void *ctx) {
    (void)ctx;
    // Not remembered: another image may load Substitute later.
    return dlsym(RTLD_DEFAULT, "substitute_hook_functions") ||
           process_exports_from_substitute("MSHookFunction") ||
           process_exports_from_substitute("SubHookFunction") ||
           hk_provider_library_available(&g_library);
}

static bool substitute_activate(void *ctx, hk_prepare_diag_t *out_diag) {
    (void)ctx;
    if (hk_provider_library_load(&g_library, &out_diag->observed_effects)) {
        return true;
    }
    out_diag->error_message =
        "Substitute/Cydia Substrate function-hook ABI is unavailable";
    return false;
}

static int substitute_hook(void *ctx, void *target, void *replacement,
                           void **out_original) {
    (void)ctx;
    if (g_substitute_hook) {
        const struct substitute_function_hook hook = {
            .function = target,
            .replacement = replacement,
            .old_ptr = out_original,
        };
        return g_substitute_hook(&hook, 1, NULL, 0);
    }
    // MSHookFunction returns nothing; these are its only signs of failure.
    errno = 0;
    g_ms_hook(target, replacement, out_original);
    return errno == 0 && *out_original ? 0 : -1;
}

static bool substitute_read(void *ctx, uintptr_t target, uint8_t *out, size_t size) {
    (void)ctx;
#if defined(__arm__)
    target &= ~(uintptr_t)1u;  // Thumb bit
#endif
    vm_size_t copied = 0;
    return vm_read_overwrite(mach_task_self(), target, size, (vm_address_t)out,
                             &copied) == KERN_SUCCESS && copied == size;
}

const hk_provider_calls_t hk_platform_substitute = {
    .available = substitute_available,
    .activate = substitute_activate,
    .hook = substitute_hook,
    .read = substitute_read,
};

#if !defined(__LP64__)

#include <mach-o/dyld.h>

#include "../core/HKRuntimeInternal.h"

typedef struct {
    void *(*get_image)(const char *path);
    void *(*find_symbol)(void *image, const char *name);
    struct substitute_image *(*open_image)(const char *path);
    void (*close_image)(struct substitute_image *image);
    int (*find_private)(struct substitute_image *image, const char **names,
                        void **addresses, size_t count);
} symbol_finder_t;

static symbol_finder_t g_finder;

static bool has_ms_finder(const symbol_finder_t *finder) {
    return finder->get_image && finder->find_symbol;
}

static bool has_substitute_finder(const symbol_finder_t *finder) {
    return finder->open_image && finder->close_image && finder->find_private;
}

static void *either_symbol(void *handle, const char *first, const char *second) {
    void *symbol = dlsym(handle, first);
    return symbol ? symbol : dlsym(handle, second);
}

static bool finder_bind(void *handle) {
    const symbol_finder_t finder = {
        .get_image = (void *(*)(const char *))either_symbol(
            handle, "MSGetImageByName", "SubGetImageByName"),
        .find_symbol = (void *(*)(void *, const char *))either_symbol(
            handle, "MSFindSymbol", "SubFindSymbol"),
        .open_image = (struct substitute_image *(*)(const char *))dlsym(
            handle, "substitute_open_image"),
        .close_image = (void (*)(struct substitute_image *))dlsym(
            handle, "substitute_close_image"),
        .find_private = (int (*)(struct substitute_image *, const char **, void **,
                                 size_t))dlsym(handle, "substitute_find_private_syms"),
    };
    if (!has_ms_finder(&finder) && !has_substitute_finder(&finder)) {
        return false;
    }
    g_finder = finder;
    return true;
}

static hk_provider_library_t g_finder_library = {
    .paths = { SUBSTITUTE_PATH, SUBSTRATE_PATH },
    .bind = finder_bind,
    .search_process = true,
    .lock = PTHREAD_MUTEX_INITIALIZER,
};

static void *find_in_image(const char *path, const char *name) {
    if (has_substitute_finder(&g_finder)) {
        struct substitute_image *image = g_finder.open_image(path);
        if (image) {
            void *address = NULL;
            (void)g_finder.find_private(image, &name, &address, 1);
            g_finder.close_image(image);
            if (address) {
                return address;
            }
        }
    }
    void *image = has_ms_finder(&g_finder) ? g_finder.get_image(path) : NULL;
    return image ? g_finder.find_symbol(image, name) : NULL;
}

void *hk_platform_find_symbol(const char *image_path, const char *symbol_name) {
    if (!image_path) {
        void *address = dlsym(RTLD_DEFAULT, symbol_name);
        if (!address && symbol_name[0] == '_') {
            address = dlsym(RTLD_DEFAULT, symbol_name + 1);
        }
        if (address) {
            return address;
        }
    }
    hk_effects_t effects = 0;
    if (!hk_provider_library_load(&g_finder_library, &effects)) {
        return NULL;
    }
    if (image_path) {
        return find_in_image(image_path, symbol_name);
    }
    for (uint32_t i = 0; i < _dyld_image_count(); i++) {
        const char *path = _dyld_get_image_name(i);
        void *address = path ? find_in_image(path, symbol_name) : NULL;
        if (address) {
            return address;
        }
    }
    return NULL;
}

#endif // !__LP64__
