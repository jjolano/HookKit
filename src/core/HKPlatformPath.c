#include "HKPlatformPath.h"

#include <string.h>

#if defined(HOOKKIT_CANONICAL_3)
#include <limits.h>
#if defined(HK_ROOTHIDE)
#include <roothide.h>
#elif defined(HK_ROOTLESS)
#include <libroot.h>
#endif
#endif

static const char *const k_ellekit_paths[] = {
    "/usr/lib/libellekit.dylib",
    "/usr/lib/libhooker.dylib",
};

static const char *const k_substitute_paths[] = {
    "/usr/lib/libsubstitute.0.dylib",
    "/Library/Frameworks/CydiaSubstrate.framework/CydiaSubstrate",
};

const char *hk_platform_jb_path(const char *path, char *buf, size_t buflen) {
#if defined(HK_ROOTHIDE)
    (void)buf;
    (void)buflen;
    const char *resolved = jbroot(path);  // process-lifetime cache
    return resolved ? resolved : path;
#elif defined(HK_ROOTLESS)
    char tmp[PATH_MAX];
    const char *resolved = libroot_dyn_jbrootpath(path, tmp);
    if (resolved) {
        size_t len = strlen(resolved);
        if (len < buflen) {
            memcpy(buf, resolved, len + 1);
            return buf;
        }
    }
    return path;
#else
    (void)buf;
    (void)buflen;
    return path;
#endif
}

const char *const *hk_platform_ellekit_paths(size_t *count) {
    if (count) {
        *count = sizeof(k_ellekit_paths) / sizeof(k_ellekit_paths[0]);
    }
    return k_ellekit_paths;
}

const char *const *hk_platform_substitute_paths(size_t *count) {
    if (count) {
        *count = sizeof(k_substitute_paths) / sizeof(k_substitute_paths[0]);
    }
    return k_substitute_paths;
}

bool hk_platform_image_is_substrate(const char *path) {
    return path &&
        (strstr(path, "substitute") != NULL ||
         strstr(path, "CydiaSubstrate") != NULL);
}

bool hk_platform_image_is_ellekit(const char *path) {
    return path &&
        (strstr(path, "ellekit") != NULL ||
         strstr(path, "hooker") != NULL ||
         strstr(path, "libhooker") != NULL);
}
