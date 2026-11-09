#ifndef HK_CORE_PLATFORM_PATH_H
#define HK_CORE_PLATFORM_PATH_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// Resolves a rootfs-absolute path through the active jailbreak root. Returns
// the input path unchanged when no translation applies. `buf` must hold at
// least PATH_MAX bytes.
const char *hk_platform_jb_path(const char *path, char *buf, size_t buflen);

const char *const *hk_platform_ellekit_paths(size_t *count);
const char *const *hk_platform_substitute_paths(size_t *count);

// Image-name classifiers for the ambiguous MSHookFunction/SubHookFunction
// symbols other substrates may also export.
bool hk_platform_image_is_substrate(const char *path);
bool hk_platform_image_is_ellekit(const char *path);

#ifdef __cplusplus
}
#endif

#endif // HK_CORE_PLATFORM_PATH_H
