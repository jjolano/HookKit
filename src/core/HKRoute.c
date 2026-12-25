#include "HKRoute.h"

#include "HKHookSpec.h"

// The two public enums agree on bits 0-3 and then diverge.
static hk_constraints_t forbid_bit(hk_effects_t effect) {
    switch (effect) {
    case HK_EFFECT_TARGET_TEXT_MUTATION:     return HK_FORBID_TARGET_TEXT_PATCH;
    case HK_EFFECT_IMPORT_MUTATION:          return HK_FORBID_IMPORT_SLOT_PATCH;
    case HK_EFFECT_OBJC_METADATA_MUTATION:   return HK_FORBID_OBJC_METADATA_CHANGE;
    case HK_EFFECT_SWIFT_VTABLE_MUTATION:    return HK_FORBID_SWIFT_VTABLE_CHANGE;
    case HK_EFFECT_EXECUTABLE_ALLOCATION:    return HK_FORBID_DYNAMIC_EXECUTABLE_MEMORY;
    case HK_EFFECT_STATIC_CONTINUATION_USE:  return HK_FORBID_STATIC_CONTINUATION;
    case HK_EFFECT_PRIVATE_SYMBOL_SCAN:      return HK_FORBID_PRIVATE_SYMBOL_SCAN;
    case HK_EFFECT_PROVIDER_ACTIVATION:      return HK_FORBID_PROVIDER_ACTIVATION;
    case HK_EFFECT_PROVIDER_IMAGE_LOAD:      return HK_FORBID_PROVIDER_IMAGE_LOAD;
    case HK_EFFECT_CALLBACK_REGISTRATION:    return HK_FORBID_CALLBACK_REGISTRATION;
    case HK_EFFECT_THREAD_CREATION:          return HK_FORBID_THREAD_CREATION;
    case HK_EFFECT_UNKNOWN_PROCESS_MUTATION: return HK_FORBID_UNKNOWN_COMMIT_EFFECTS;
    default:                                 return 0;
    }
}

static bool effects_allowed(hk_effects_t effects, const hk_hook_spec_t *spec) {
    hk_constraints_t constraints = spec->constraints;
    if (spec->continuation_policy == HK_CONTINUATION_NO_DYNAMIC_EXECUTABLE_MEMORY) {
        constraints |= HK_FORBID_DYNAMIC_EXECUTABLE_MEMORY;
    }
    while (effects) {
        const hk_effects_t lowest = effects & (~effects + 1);
        if ((forbid_bit(lowest) & constraints) != 0) {
            return false;
        }
        effects &= ~lowest;
    }
    return true;
}

static bool certified(const hk_runtime_t *runtime,
                      const hk_registered_engine_t *registered) {
    if (runtime->platform_architecture == 0) {
        return true;
    }
    const hk_engine_capabilities_t *caps = &registered->engine->capabilities;
    return (caps->certified_architectures & runtime->platform_architecture) != 0 &&
           (caps->minimum_ios_version == 0 ||
            (runtime->platform_ios_version != 0 &&
             runtime->platform_ios_version >= caps->minimum_ios_version));
}

static bool available(const hk_registered_engine_t *registered) {
    return !registered->engine->available ||
           registered->engine->available(registered->ctx);
}

bool hk_route_engine_usable(const hk_runtime_t *runtime,
                            const hk_registered_engine_t *registered) {
    return certified(runtime, registered) && available(registered);
}

// Exact image scope can only be claimed against a populated catalog.
static hk_reachability_t reach_for(const hk_runtime_t *runtime,
                                   const hk_engine_capabilities_t *caps,
                                   const hk_hook_spec_t *spec) {
    if (hk_spec_has_image_scope(spec) &&
        hk_image_catalog_count(runtime->catalog) != 0) {
        return caps->achievable_reach;
    }
    return caps->achievable_reach & ~(hk_reachability_t)HK_REACH_EXACT_IMAGE_SCOPE;
}

// A restricted defining image is a promise about where the symbol comes from.
// Rebinding only controls which importers change, so it cannot keep it.
static bool honors_defining_image(const hk_engine_capabilities_t *caps,
                                  const hk_hook_spec_t *spec) {
    return spec->target_kind != HK_TARGET_FUNCTION_SYMBOL ||
           spec->target.symbol.defining_image.kind == HK_IMAGE_ANY_LOADED ||
           (caps->achievable_reach & HK_REACH_EXACT_IMAGE_SCOPE) != 0;
}

static bool in_mask_or_any(uint32_t mask, unsigned value) {
    return mask == 0 || (value < 32 && (mask & (1u << value)) != 0);
}

static bool eligible(const hk_runtime_t *runtime,
                     const hk_registered_engine_t *registered,
                     const hk_hook_spec_t *spec, hk_reachability_t reach) {
    const hk_engine_vtable_t *engine = registered->engine;
    const hk_engine_capabilities_t *caps = &engine->capabilities;
    // The probes come last: they may read files or the target.
    return (caps->target_kinds & HK_TARGET_KIND_BIT(spec->target_kind)) != 0 &&
           (spec->required_reach & ~reach) == 0 &&
           in_mask_or_any(caps->original_requirements, spec->original_requirement) &&
           in_mask_or_any(caps->install_contexts, runtime->install_context) &&
           effects_allowed(caps->prepare_effects | caps->commit_effects, spec) &&
           honors_defining_image(caps, spec) &&
           hk_route_engine_usable(runtime, registered) &&
           (!engine->accepts || engine->accepts(registered->ctx, spec));
}

const hk_registered_engine_t *hk_route_select(const hk_runtime_t *runtime,
                                              const hk_hook_spec_t *spec,
                                              hk_reachability_t *out_reach) {
    const hk_registered_engine_t *best = NULL;
    int best_preferred = -1;
    for (size_t i = 0; i < runtime->engine_count; i++) {
        const hk_registered_engine_t *candidate = &runtime->engines[i];
        const hk_reachability_t reach =
            reach_for(runtime, &candidate->engine->capabilities, spec);
        if (!eligible(runtime, candidate, spec, reach)) {
            continue;
        }
        const int preferred = __builtin_popcountll(reach & spec->preferred_reach);
        if (preferred > best_preferred) {
            best = candidate;
            best_preferred = preferred;
            *out_reach = reach;
        }
    }
    return best;
}
