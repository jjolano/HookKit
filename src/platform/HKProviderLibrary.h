// A hooking library installed on the device: whether it is there, and loading
// it on first use.

#ifndef HK_PLATFORM_PROVIDER_LIBRARY_H
#define HK_PLATFORM_PROVIDER_LIBRARY_H

#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>

#include "../../include/HookKit/HookKitResults.h"

typedef struct {
    // Rootful locations, tried in order. Ends with NULL.
    const char *paths[3];
    // Whether the library is on disk. Runs once: installed files do not change
    // under a running process, and checking one's signature takes ~0.3 ms.
    bool (*is_installed)(void);
    // Keeps the functions it needs from an opened image. False, having kept
    // nothing, when any is missing.
    bool (*bind)(void *handle);
    // Accept functions an image already in the process exports.
    bool search_process;

    // Guards the rest, and the calls of a library that is not thread-safe.
    pthread_mutex_t lock;
    bool searched;
    bool installed;
    bool bound;
} hk_provider_library_t;

bool hk_provider_library_available(hk_provider_library_t *library);

// Loads and binds the library unless that has happened. Adds the effects of
// doing so to *effects, also when it fails.
bool hk_provider_library_load(hk_provider_library_t *library, hk_effects_t *effects);

// Whether the library file at a rootful path would load and exports `symbol`.
// Several substrates install shims under each other's names, so a file's name
// does not say which one it is. Does not load it.
bool hk_library_file_exports(const char *path, const char *symbol);

#endif // HK_PLATFORM_PROVIDER_LIBRARY_H
