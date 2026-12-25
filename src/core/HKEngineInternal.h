// Contract between the core lifecycle and the compiled-in engines. Not public:
// callers never register an engine.

#ifndef HK_CORE_ENGINE_INTERNAL_H
#define HK_CORE_ENGINE_INTERNAL_H

#include <stddef.h>
#include <stdint.h>

#include "../../include/HookKit/HookKitPlan.h"
#include "../../include/HookKit/HookKitResults.h"
#include "../../include/HookKit/HookKitTargets.h"
#include "HKArtifactSink.h"

typedef uint32_t hk_original_requirement_mask_t;
#define HK_ORIGINAL_REQ_BIT(req) (1u << (uint32_t)(req))
#define HK_ORIGINAL_REQ_ALL (HK_ORIGINAL_REQ_BIT(HK_ORIGINAL_NONE) | \
                             HK_ORIGINAL_REQ_BIT(HK_ORIGINAL_DIRECT_PREDECESSOR) | \
                             HK_ORIGINAL_REQ_BIT(HK_ORIGINAL_CALLABLE_CONTINUATION))

typedef uint32_t hk_target_kind_mask_t;
#define HK_TARGET_KIND_BIT(kind) (1u << (uint32_t)(kind))

typedef uint32_t hk_install_context_mask_t;
#define HK_INSTALL_CONTEXT_BIT(context) (1u << (uint32_t)(context))
#define HK_INSTALL_CONTEXT_ALL (HK_INSTALL_CONTEXT_BIT(HK_INSTALL_CONTEXT_EARLY_PROCESS) | \
                                HK_INSTALL_CONTEXT_BIT(HK_INSTALL_CONTEXT_MAIN_THREAD_SERIALIZED) | \
                                HK_INSTALL_CONTEXT_BIT(HK_INSTALL_CONTEXT_RUNTIME_SERIALIZED) | \
                                HK_INSTALL_CONTEXT_BIT(HK_INSTALL_CONTEXT_ARBITRARY_RUNTIME))

typedef uint32_t hk_engine_architecture_mask_t;
#define HK_ENGINE_ARCHITECTURE_ARM64  (1u << 0)
#define HK_ENGINE_ARCHITECTURE_ARM64E (1u << 1)
#define HK_ENGINE_ARCHITECTURE_ARMV7  (1u << 2)
#define HK_ENGINE_ARCHITECTURE_ARMV7S (1u << 3)
#define HK_ENGINE_ARCHITECTURE_64_BIT (HK_ENGINE_ARCHITECTURE_ARM64 | \
                                       HK_ENGINE_ARCHITECTURE_ARM64E)
#define HK_ENGINE_ARCHITECTURE_ALL (HK_ENGINE_ARCHITECTURE_64_BIT | \
                                    HK_ENGINE_ARCHITECTURE_ARMV7 | \
                                    HK_ENGINE_ARCHITECTURE_ARMV7S)

// Same encoding as Apple's __IPHONE_OS_VERSION_*: 15.0.0 is 150000.
#define HK_ENGINE_IOS_VERSION(major, minor, patch) \
    ((uint32_t)(major) * 10000u + (uint32_t)(minor) * 100u + (uint32_t)(patch))

typedef struct {
    const char *engine_id;
    // Token callers select a backend by; engines that share one are enumerated
    // as one backend. NULL means engine_id.
    const char *backend_group;
    const char *display_name;
    hk_target_kind_mask_t target_kinds;
    // Zero means any, here and for original_requirements.
    hk_install_context_mask_t install_contexts;
    hk_original_requirement_mask_t original_requirements;
    hk_engine_architecture_mask_t certified_architectures;
    uint32_t minimum_ios_version;
    // EXACT_IMAGE_SCOPE here is what the engine can enforce given a populated
    // image catalog; without one the router does not claim it.
    hk_reachability_t achievable_reach;
    // Upper bounds. Observing anything else fails the operation.
    hk_effects_t prepare_effects;
    hk_effects_t commit_effects;
    // Can install on top of a replacement this same engine installed earlier.
    bool chainable;
    // Stays eligible under a backend override that does not name it.
    bool always_eligible;
} hk_engine_capabilities_t;

typedef enum {
    HK_PREPARE_OK = 0,
    HK_PREPARE_FAILED,
    // The request was conditional and its target is absent.
    HK_PREPARE_NOT_APPLICABLE,
} hk_prepare_result_t;

// Messages have static lifetime. Zero/NULL mean none.
typedef struct {
    int64_t error_code;
    const char *error_message;
    hk_effects_t observed_effects;
} hk_prepare_diag_t;

typedef enum {
    HK_VERIFY_UNAVAILABLE = 0,
    HK_VERIFY_OK,
    HK_VERIFY_FAILED,
} hk_verify_result_t;

typedef struct {
    int64_t error_code;
    const char *error_message;
} hk_verify_diag_t;

// The core calls these only with a target kind the engine declares, the context
// it was registered with, and what prepare produced. Only prepare and commit
// are mandatory.
typedef struct hk_engine_vtable {
    hk_engine_capabilities_t capabilities;

    // Routing probes. Neither may touch the target or activate a provider.
    bool (*available)(void *engine_ctx);
    bool (*accepts)(void *engine_ctx, const hk_hook_spec_t *spec);

    // Sets *out_prepared only when returning HK_PREPARE_OK. Exactly one release
    // follows if it is non-NULL.
    hk_prepare_result_t (*prepare)(void *engine_ctx,
                                   const hk_hook_spec_t *spec,
                                   void **out_prepared,
                                   hk_prepare_diag_t *out_diag);

    // Read-only: does the target still hold what prepare captured, and is
    // that the predecessor `expected` names? Commit makes the same check
    // before its own write; the core also asks every mandatory member of a
    // domain before the domain's first write. NULL means nothing can go stale.
    bool (*revalidate)(void *engine_ctx, const hk_hook_spec_t *spec,
                       void *prepared, const hk_predecessor_t *expected);

    hk_mutation_state_t (*commit)(void *engine_ctx, const hk_hook_spec_t *spec,
                                  void *prepared, hk_artifact_sink_t *sink);

    // Independent readback after a COMPLETE commit.
    hk_verify_result_t (*verify)(void *engine_ctx, const hk_hook_spec_t *spec,
                                 void *prepared, hk_verify_diag_t *out_diag);

    void (*release)(void *engine_ctx, void *prepared);

    // Describes the continuation a preparation built. False leaves *out alone.
    bool (*inspect_continuation)(void *engine_ctx, void *prepared,
                                 hk_continuation_info_t *out);
} hk_engine_vtable_t;

// Both must outlive the runtime. False when the runtime is full.
bool hk_runtime_register_engine(hk_runtime_t *runtime,
                                const hk_engine_vtable_t *engine, void *engine_ctx);

#endif // HK_CORE_ENGINE_INTERNAL_H
