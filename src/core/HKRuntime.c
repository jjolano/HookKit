#include "HKRuntimeInternal.h"

#include <pthread.h>
#include <stdlib.h>

#include "HKCompat.h"
#include "HKIDs.h"

hk_status_t hk_runtime_create_with_backend_override(
    const hk_runtime_config_t *config, const char *backend_ids,
    hk_runtime_t **out_runtime) {
    if (!out_runtime) {
        return HK_STATUS_INVALID_ARGUMENT;
    }
    *out_runtime = NULL;
    // Larger is a newer caller, whose extra fields are ignored.
    if (config && config->struct_size < sizeof(*config)) {
        return HK_STATUS_INVALID_ARGUMENT;
    }
    hk_runtime_t *runtime = calloc(1, sizeof(*runtime));
    if (!runtime) {
        return HK_STATUS_OUT_OF_MEMORY;
    }
    runtime->owner_id = hk_id_generate();
    runtime->install_context =
        config ? config->install_context : HK_INSTALL_CONTEXT_EARLY_PROCESS;
    runtime->catalog = hk_image_catalog_create();
    if (!runtime->catalog || hk_platform_attach(runtime) != HK_STATUS_OK) {
        hk_runtime_release(runtime);
        return HK_STATUS_OUT_OF_MEMORY;
    }
    (void)hk_runtime_refresh_images(runtime, NULL);
    if (backend_ids) {
        hk_runtime_apply_backend_override(runtime, backend_ids);
    }
    *out_runtime = runtime;
    return HK_STATUS_OK;
}

hk_status_t hk_runtime_create(const hk_runtime_config_t *config,
                              hk_runtime_t **out_runtime) {
    return hk_runtime_create_with_backend_override(config, NULL, out_runtime);
}

static hk_runtime_t *g_shared_runtime;
static pthread_once_t g_shared_runtime_once = PTHREAD_ONCE_INIT;

static void create_shared_runtime(void) {
    (void)hk_runtime_create(NULL, &g_shared_runtime);
}

hk_runtime_t *hk_shared_runtime(void) {
    pthread_once(&g_shared_runtime_once, create_shared_runtime);
    return g_shared_runtime;
}

void hk_runtime_shutdown(hk_runtime_t *runtime) {
    (void)runtime;
}

void hk_runtime_release(hk_runtime_t *runtime) {
    if (!runtime) {
        return;
    }
    // Deferred hooks may still hold resources of the platform's engines.
    hk_runtime_free_pending_hooks(runtime);
    hk_platform_detach(runtime);
    hk_image_catalog_destroy(runtime->catalog);
    hk_artifact_history_clear(&runtime->artifacts);
    free(runtime);
}

hk_id_t hk_runtime_owner_id(const hk_runtime_t *runtime) {
    return runtime ? runtime->owner_id : (hk_id_t){0};
}

bool hk_runtime_register_engine(hk_runtime_t *runtime,
                                const hk_engine_vtable_t *engine, void *ctx) {
    if (runtime->engine_count == HK_RUNTIME_MAX_ENGINES) {
        return false;
    }
    runtime->engines[runtime->engine_count++] = (hk_registered_engine_t){ engine, ctx };
    return true;
}

hk_status_t hk_runtime_refresh_images(hk_runtime_t *runtime, uint32_t *out_added) {
    if (out_added) {
        *out_added = 0;
    }
    if (!runtime) {
        return HK_STATUS_INVALID_ARGUMENT;
    }
#if defined(__APPLE__)
    size_t added = 0;
    const bool complete =
        hk_image_catalog_populate_from_dyld(runtime->catalog, &added);
    if (out_added) {
        *out_added = (uint32_t)added;
    }
    return complete ? HK_STATUS_OK : HK_STATUS_INTERNAL_ERROR;
#else
    return HK_STATUS_UNAVAILABLE;
#endif
}

hk_status_t hk_runtime_copy_artifacts(const hk_runtime_t *runtime,
                                      hk_artifact_snapshot_t **out_snapshot) {
    if (out_snapshot) {
        *out_snapshot = NULL;
    }
    if (!runtime || !out_snapshot) {
        return HK_STATUS_INVALID_ARGUMENT;
    }
    return hk_artifact_history_snapshot(&runtime->artifacts, out_snapshot);
}

static bool find_mapped_image(void *found, const hk_image_entry_t *entry) {
    *(bool *)found = entry->header != NULL;
    return !*(bool *)found;
}

bool hk_runtime_image_loaded(const hk_runtime_t *runtime,
                             const hk_image_selector_t *selector) {
    bool found = false;
    hk_image_catalog_match(runtime->catalog, selector, find_mapped_image, &found);
    return found;
}
