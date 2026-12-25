#ifndef HK_CORE_RUNTIME_INTERNAL_H
#define HK_CORE_RUNTIME_INTERNAL_H

#include <stddef.h>

#include "../../include/HookKit/HookKitRuntime.h"
#include "HKArtifactLedger.h"
#include "HKEngineInternal.h"
#include "HKImageCatalog.h"

#define HK_RUNTIME_MAX_ENGINES 16

typedef struct {
    const hk_engine_vtable_t *engine;
    void *ctx;
} hk_registered_engine_t;

struct hk_runtime {
    hk_id_t owner_id;
    hk_install_context_t install_context;

    // In routing order. Set up by hk_platform_attach; empty on a host.
    hk_registered_engine_t engines[HK_RUNTIME_MAX_ENGINES];
    size_t engine_count;
    struct hk_platform *platform;
    // Zero on a host, which waives certification.
    hk_engine_architecture_mask_t platform_architecture;
    uint32_t platform_ios_version;

    hk_image_catalog_t *catalog;

    // Hooks still waiting for their target when their plan was released.
    hk_hook_t **pending;
    size_t pending_count;
    size_t pending_capacity;

    hk_artifact_history_t artifacts;
};

// The device binding, implemented in src/platform. Attach registers the
// platform's engines and describes the platform; detach frees what attach made.
hk_status_t hk_platform_attach(hk_runtime_t *runtime);
void hk_platform_detach(hk_runtime_t *runtime);
#if !defined(__LP64__)
// 32-bit images are resolved by the installed Substitute or Substrate.
void *hk_platform_find_symbol(const char *image_path, const char *symbol_name);
#endif

// Deferred-hook queue (HKPending.c). Adopt takes ownership from a plan being
// released; false (out of memory) leaves ownership with the caller.
bool hk_runtime_adopt_pending_hook(hk_runtime_t *runtime, hk_hook_t *hook);
void hk_runtime_free_pending_hooks(hk_runtime_t *runtime);

// Backend selection (HKBackends.c). Drops every engine the comma- or
// space-separated list does not name and orders the rest by it.
void hk_runtime_apply_backend_override(hk_runtime_t *runtime,
                                       const char *backend_ids);

#endif // HK_CORE_RUNTIME_INTERNAL_H
