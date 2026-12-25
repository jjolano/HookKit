#ifndef HOOKKIT_RUNTIME_H
#define HOOKKIT_RUNTIME_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "HookKitBase.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct hk_runtime hk_runtime_t;
typedef struct hk_report hk_report_t;
typedef struct hk_artifact_snapshot hk_artifact_snapshot_t;

// What the caller promises about when it installs hooks. Engines that need more
// than that are not used.
typedef enum {
    HK_INSTALL_CONTEXT_EARLY_PROCESS = 0,
    HK_INSTALL_CONTEXT_MAIN_THREAD_SERIALIZED,
    HK_INSTALL_CONTEXT_RUNTIME_SERIALIZED,
    HK_INSTALL_CONTEXT_ARBITRARY_RUNTIME,
} hk_install_context_t;

// The callbacks below are never called. They remain because hk_runtime_config_t
// has always had them.
typedef void (*hk_task_fn)(void *task_context);

typedef bool (*hk_executor_submit_fn)(
    void *executor_context,
    hk_task_fn task,
    void *task_context);

typedef void (*hk_diagnostic_callback_fn)(
    void *diagnostic_context,
    hk_string_view_t message);

// Called once per backend; return false to stop. `backend_id` can be passed to
// hk_runtime_create_with_backend_override. Both strings are valid only during the
// call.
typedef bool (*hk_backend_enumerator_fn)(
    void *context,
    hk_string_view_t backend_id,
    hk_string_view_t display_name);

typedef struct {
    HK_STRUCT_HEADER;

    // Ignored, as are the next three.
    hk_executor_submit_fn submit;
    void *executor_context;

    hk_diagnostic_callback_fn diagnostic_callback;
    void *diagnostic_context;

    hk_install_context_t install_context;
} hk_runtime_config_t;

hk_status_t hk_runtime_create(
    const hk_runtime_config_t *config,
    hk_runtime_t **out_runtime);

// Limits the runtime to the backends in a comma- or space-separated list. Of
// those that serve a request equally well, the first in the list is used; if that
// one then refuses the target, the others are not tried. The Objective-C engine is always available besides. A list that
// names no known backend leaves no way to hook functions or memory; NULL does not
// limit anything.
hk_status_t hk_runtime_create_with_backend_override(
    const hk_runtime_config_t *config,
    const char *backend_ids,
    hk_runtime_t **out_runtime);

// One runtime for the whole process, created on first use with the default
// configuration. Never release it. NULL if it could not be created.
hk_runtime_t *hk_shared_runtime(void);

// Neither removes a hook: installed ones keep working, as do their originals.
// Shutdown does nothing.
void hk_runtime_shutdown(hk_runtime_t *runtime);
void hk_runtime_release(hk_runtime_t *runtime);

hk_id_t hk_runtime_owner_id(const hk_runtime_t *runtime);

// Lists the backends that work on this device, in order of preference.
// Activates none of them.
hk_status_t hk_runtime_enumerate_backends(
    hk_runtime_t *runtime,
    hk_backend_enumerator_fn enumerator,
    void *context);

// Updates the runtime's list of loaded images. HookKit is not told when that
// changes, so call this after images were loaded or unloaded, and before
// hk_runtime_drain_pending if a target may be in one of them. No image may be
// loaded or unloaded meanwhile, nor the runtime used. `out_added` counts new
// images. HK_STATUS_INTERNAL_ERROR means that an image was left out because it
// could not be read, or that memory ran out and nothing changed;
// HK_STATUS_UNAVAILABLE that this platform has no dyld.
hk_status_t hk_runtime_refresh_images(
    hk_runtime_t *runtime,
    uint32_t *out_added);

// Tries again to install the hooks that wait for their target to appear. Nothing
// else does: HookKit has no thread of its own.
hk_status_t hk_runtime_drain_pending(
    hk_runtime_t *runtime,
    hk_report_t **out_report);

void hk_report_release(hk_report_t *report);

#ifdef __cplusplus
}
#endif

#endif // HOOKKIT_RUNTIME_H
