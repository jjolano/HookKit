// Internal engine contract shared by the core lifecycle and the compiled-in
// engine adapters. Not public API: callers outside this codebase never
// register an engine.

#ifndef HK_CORE_ENGINE_INTERNAL_H
#define HK_CORE_ENGINE_INTERNAL_H

#include <stddef.h>
#include <stdint.h>

#include "../../include/HookKit/HookKitPlan.h"
#include "../../include/HookKit/HookKitResults.h"
#include "../../include/HookKit/HookKitTargets.h"
#include "HKArtifactLedger.h"  // hk_artifact_sink_t

typedef uint32_t hk_original_requirement_mask_t;
#define HK_ORIGINAL_REQ_BIT(req) (1u << (uint32_t)(req))
#define HK_ORIGINAL_REQ_ALL (HK_ORIGINAL_REQ_BIT(HK_ORIGINAL_NONE) | \
                             HK_ORIGINAL_REQ_BIT(HK_ORIGINAL_DIRECT_PREDECESSOR) | \
                             HK_ORIGINAL_REQ_BIT(HK_ORIGINAL_CALLABLE_CONTINUATION))

typedef uint32_t hk_target_kind_mask_t;
#define HK_TARGET_KIND_BIT(kind) (1u << (uint32_t)(kind))

// Zero means no declared restriction and remains eligible everywhere.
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

// Matches Apple's __IPHONE_OS_VERSION_* integer encoding (15.0.0 == 150000).
#define HK_ENGINE_IOS_VERSION(major, minor, patch) \
    ((uint32_t)(major) * 10000u + (uint32_t)(minor) * 100u + (uint32_t)(patch))

typedef struct {
    const char *engine_id;
    // Selectable backend group token; NULL falls back to engine_id.
    const char *backend_group;
    const char *display_name;
    hk_target_kind_mask_t target_kinds;
    // Target kinds for which the engine can enforce the request's image
    // selector when a populated catalog is available.
    hk_target_kind_mask_t exact_image_scope_targets;
    hk_install_context_mask_t install_contexts;
    hk_engine_architecture_mask_t architectures;
    hk_engine_architecture_mask_t certified_architectures;
    // Zero is reserved for host-only fakes; production descriptors state
    // their package floor.
    uint32_t minimum_ios_version;
    hk_reachability_t achievable_reach;
    // Zero means "declares nothing", read as "any".
    hk_original_requirement_mask_t original_requirements;
    hk_effects_t prepare_effects;
    hk_effects_t commit_effects;
    // Target kinds for which an existing replacement can be installed on top
    // of the current head when the engine validates the predecessor witness.
    hk_target_kind_mask_t chainable_target_kinds;
    // Facade-native engines remain eligible under an explicit backend
    // override; a provider selection never disables an ObjC message hook.
    bool always_eligible;
} hk_engine_capabilities_t;

// The two enums agree on bits 0-3 and then diverge, so this mapping cannot be
// a mask-and-compare.
static inline hk_constraints_t hk_effect_forbid_bit(hk_effects_t effect) {
    switch (effect) {
        case HK_EFFECT_TARGET_TEXT_MUTATION:    return HK_FORBID_TARGET_TEXT_PATCH;
        case HK_EFFECT_IMPORT_MUTATION:         return HK_FORBID_IMPORT_SLOT_PATCH;
        case HK_EFFECT_OBJC_METADATA_MUTATION:  return HK_FORBID_OBJC_METADATA_CHANGE;
        case HK_EFFECT_SWIFT_VTABLE_MUTATION:   return HK_FORBID_SWIFT_VTABLE_CHANGE;
        case HK_EFFECT_EXECUTABLE_ALLOCATION:   return HK_FORBID_DYNAMIC_EXECUTABLE_MEMORY;
        case HK_EFFECT_STATIC_CONTINUATION_USE: return HK_FORBID_STATIC_CONTINUATION;
        case HK_EFFECT_PRIVATE_SYMBOL_SCAN:     return HK_FORBID_PRIVATE_SYMBOL_SCAN;
        case HK_EFFECT_PROVIDER_ACTIVATION:     return HK_FORBID_PROVIDER_ACTIVATION;
        case HK_EFFECT_PROVIDER_IMAGE_LOAD:     return HK_FORBID_PROVIDER_IMAGE_LOAD;
        case HK_EFFECT_CALLBACK_REGISTRATION:   return HK_FORBID_CALLBACK_REGISTRATION;
        case HK_EFFECT_THREAD_CREATION:         return HK_FORBID_THREAD_CREATION;
        case HK_EFFECT_UNKNOWN_PROCESS_MUTATION:return HK_FORBID_UNKNOWN_COMMIT_EFFECTS;
        default:                                return 0;
    }
}

static inline hk_constraints_t hk_effective_constraints(
    hk_constraints_t constraints,
    hk_continuation_policy_t continuation_policy)
{
    if (continuation_policy == HK_CONTINUATION_NO_DYNAMIC_EXECUTABLE_MEMORY) {
        constraints |= HK_FORBID_DYNAMIC_EXECUTABLE_MEMORY;
    }
    return constraints;
}

typedef enum {
    HK_PREPARE_OK = 0,
    HK_PREPARE_FAILED,
    // Correctly nothing to do: the request was conditional and its target is
    // absent, so the request is satisfied rather than failed.
    HK_PREPARE_NOT_APPLICABLE,
} hk_prepare_result_t;

typedef struct {
    int64_t error_code;         // engine-defined; 0 when none
    const char *error_message;  // static lifetime; NULL when none
    hk_effects_t observed_effects;
} hk_prepare_diag_t;

typedef enum {
    HK_VERIFY_UNAVAILABLE = 0,
    HK_VERIFY_OK,
    HK_VERIFY_FAILED,
} hk_verify_result_t;

typedef struct {
    int64_t error_code;
    const char *error_message;  // static lifetime; NULL when none
} hk_verify_diag_t;

// Optional versioned discovery/analysis results. The descriptor remains the
// conservative upper bound; these let a provider refine availability and
// route rank without touching a target.
typedef struct {
    bool available;
} hk_engine_discovery_t;

typedef struct {
    bool eligible;
    hk_reachability_t achieved_reach;
    hk_effects_t required_prepare_effects;
    hk_effects_t required_commit_effects;
    uint32_t route_rank;
} hk_engine_analysis_t;

typedef struct hk_engine_vtable {
    hk_engine_capabilities_t (*describe)(void);

    bool (*discover)(void *engine_ctx, hk_engine_discovery_t *out);
    bool (*analyze_operation)(void *engine_ctx,
                              const hk_hook_spec_t *request,
                              hk_engine_analysis_t *out);

    // Prepared state ownership: exactly one release_prepared call follows
    // every HK_PREPARE_OK. Returning anything else must leave *out_prepared
    // untouched.
    hk_prepare_result_t (*prepare_one_ctx_status)(void *engine_ctx,
                                                  const hk_hook_spec_t *spec,
                                                  void **out_prepared,
                                                  hk_prepare_diag_t *out_diag);

    // Read-only: does the target still hold what prepare captured, and does
    // the captured predecessor match the one `expected` requires? Commit makes
    // the same check before its own write; the core asks every mandatory
    // member first so a stale one stops its domain before anything is written.
    // NULL means prepare captured nothing that can go stale.
    bool (*revalidate_one_ctx)(void *engine_ctx,
                               const hk_hook_spec_t *spec,
                               void *prepared,
                               const hk_artifact_sink_t *expected);

    // `prepared` is exactly what prepare produced for this hook. The engine
    // does not release it.
    hk_mutation_state_t (*commit_one_ctx)(void *engine_ctx,
                                          const hk_hook_spec_t *spec,
                                          void *prepared,
                                          hk_artifact_sink_t *sink);

    hk_verify_result_t (*verify_one_ctx)(void *engine_ctx,
                                         const hk_hook_spec_t *spec,
                                         void *prepared,
                                         hk_verify_diag_t *out_diag);

    // Called exactly once per successful preparation; may be NULL when the
    // prepared state needs no cleanup.
    void (*release_prepared)(void *engine_ctx, void *prepared);

    // Optional continuation inspection after preparation and before commit.
    hk_verify_result_t (*inspect_continuation)(
        void *engine_ctx,
        const hk_hook_spec_t *spec,
        void *prepared,
        hk_continuation_info_t *out_info,
        hk_verify_diag_t *out_diag);
} hk_engine_vtable_t;

static inline bool hk_engine_discoverable(const hk_engine_vtable_t *engine,
                                          void *engine_ctx) {
    if (!engine || !engine->describe) {
        return false;
    }
    if (!engine->discover) {
        return true;
    }
    hk_engine_discovery_t discovery = {0};
    return engine->discover(engine_ctx, &discovery) && discovery.available;
}

// Eligibility per the engine contract: target kind, required reach, original
// requirement, and declared effects against the request's effective
// constraints. Install context and platform are checked by the router.
static inline bool hk_engine_eligible_minimal_full(
    const hk_engine_capabilities_t *caps,
    hk_target_kind_t target_kind,
    hk_reachability_t required_reach,
    hk_original_requirement_t original_requirement,
    hk_constraints_t effective_constraints)
{
    if (!(caps->target_kinds & HK_TARGET_KIND_BIT(target_kind))) {
        return false;
    }
    if ((required_reach & ~caps->achievable_reach) != 0) {
        return false;
    }
    if (caps->original_requirements != 0 &&
        !(caps->original_requirements & HK_ORIGINAL_REQ_BIT(original_requirement))) {
        return false;
    }
    if (effective_constraints != 0) {
        const hk_effects_t phases[] = {caps->prepare_effects,
                                       caps->commit_effects};
        for (size_t phase = 0; phase < sizeof(phases) / sizeof(phases[0]); phase++) {
            for (unsigned bit = 0; bit < 64; bit++) {
                hk_effects_t effect = 1ull << bit;
                if (!(phases[phase] & effect)) {
                    continue;
                }
                hk_constraints_t forbid = hk_effect_forbid_bit(effect);
                if (forbid != 0 && (effective_constraints & forbid) != 0) {
                    return false;
                }
            }
        }
    }
    return true;
}

static inline bool hk_engine_supports_install_context(
    const hk_engine_capabilities_t *caps,
    hk_install_context_t context) {
    if (!caps || caps->install_contexts == 0) {
        return true;
    }
    if ((unsigned)context > (unsigned)HK_INSTALL_CONTEXT_ARBITRARY_RUNTIME) {
        return false;
    }
    return (caps->install_contexts & HK_INSTALL_CONTEXT_BIT(context)) != 0;
}

// Host builds have architecture == 0 and waive certification. A private test
// registration is the documented escape hatch for an otherwise uncertified
// mode.
static inline bool hk_engine_supports_platform(
    const hk_engine_capabilities_t *caps,
    hk_engine_architecture_mask_t architecture,
    uint32_t ios_version,
    bool testing_registration)
{
    if (testing_registration || architecture == 0) {
        return true;
    }
    if (!caps || caps->architectures == 0 ||
        !(caps->architectures & architecture) ||
        !(caps->certified_architectures & architecture)) {
        return false;
    }
    return caps->minimum_ios_version == 0 ||
           (ios_version != 0 && ios_version >= caps->minimum_ios_version);
}

bool hk_runtime_register_engine_for_testing(
    hk_runtime_t *runtime,
    const hk_engine_vtable_t *vtable);

bool hk_runtime_register_engine_with_context(
    hk_runtime_t *runtime,
    const hk_engine_vtable_t *vtable,
    void *engine_ctx);

void hk_runtime_apply_backend_override(hk_runtime_t *runtime,
                                       const char *backend_ids);

#endif // HK_CORE_ENGINE_INTERNAL_H
