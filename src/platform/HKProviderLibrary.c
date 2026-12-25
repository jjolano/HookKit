#include "HKProviderLibrary.h"

#include <dlfcn.h>
#include <fcntl.h>
#include <limits.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#if defined(HK_ROOTHIDE)
#include <roothide.h>
#elif defined(HK_ROOTLESS)
#include <libroot.h>
#endif

#include "../engines/HKProviderEngine.h"
#include "../resolvers/HKSymbolResolve.h"

// Where the active jailbreak puts a rootful path.
static const char *installed_path(const char *path, char buffer[PATH_MAX]) {
#if defined(HK_ROOTHIDE)
    (void)buffer;
    const char *resolved = jbroot(path);
#elif defined(HK_ROOTLESS)
    const char *resolved = libroot_dyn_jbrootpath(path, buffer);
#else
    (void)buffer;
    const char *resolved = path;
#endif
    return resolved ? resolved : path;
}

static bool image_exports(const void *file, size_t size, const char *symbol) {
    enum { CPU_ARM64 = 0x0100000c, SUBTYPE_ARM64_ALL = 0, SUBTYPE_ARM64E = 2 };
    hk_macho_image_t image;
    hk_symbol_sources_t sources;
    hk_symbol_resolution_t resolution;
    return (hk_macho_open_file(file, size, &image) == HK_MACHO_OK ||
            hk_macho_open_slice(file, size, CPU_ARM64, SUBTYPE_ARM64_ALL, &image) ==
                HK_MACHO_OK ||
            hk_macho_open_slice(file, size, CPU_ARM64, SUBTYPE_ARM64E, &image) ==
                HK_MACHO_OK) &&
           hk_symbol_sources(&image, &sources) == HK_RESOLVE_OK &&
           hk_resolve_symbol(&sources, symbol, HK_SYMBOL_NAME_C,
                             HK_SYMBOL_VISIBILITY_ANY, &resolution) == HK_RESOLVE_OK;
}

bool hk_library_file_exports(const char *path, const char *symbol) {
    char buffer[PATH_MAX];
    path = installed_path(path, buffer);
    if (!dlopen_preflight(path)) {
        return false;
    }
    const int fd = open(path, O_RDONLY);
    if (fd < 0) {
        return false;
    }
    struct stat status;
    void *image = MAP_FAILED;
    if (fstat(fd, &status) == 0 && status.st_size > 0) {
        image = mmap(NULL, (size_t)status.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    }
    close(fd);
    if (image == MAP_FAILED) {
        return false;
    }
    const bool found = image_exports(image, (size_t)status.st_size, symbol);
    munmap(image, (size_t)status.st_size);
    return found;
}

bool hk_provider_library_available(hk_provider_library_t *library) {
    pthread_mutex_lock(&library->lock);
    if (!library->searched) {
        library->installed = library->is_installed();
        library->searched = true;
    }
    const bool available = library->bound || library->installed;
    pthread_mutex_unlock(&library->lock);
    return available;
}

static bool load(const hk_provider_library_t *library, hk_effects_t *effects) {
    if (library->search_process && library->bind(RTLD_DEFAULT)) {
        *effects |= HK_PROVIDER_ACTIVATION_EFFECTS;
        return true;
    }
    for (size_t i = 0; library->paths[i]; i++) {
        char buffer[PATH_MAX];
        void *handle = dlopen(installed_path(library->paths[i], buffer),
                              RTLD_LAZY | RTLD_LOCAL);
        if (!handle) {
            continue;
        }
        // Its constructors have run, whether or not it turns out usable.
        *effects |= HK_PROVIDER_ACTIVATION_EFFECTS;
        if (library->bind(handle)) {
            return true;
        }
        dlclose(handle);
    }
    return false;
}

bool hk_provider_library_load(hk_provider_library_t *library, hk_effects_t *effects) {
    pthread_mutex_lock(&library->lock);
    if (!library->bound) {
        library->bound = load(library, effects);
    }
    const bool bound = library->bound;
    pthread_mutex_unlock(&library->lock);
    return bound;
}
