// A plan collects hooks and installs them in three steps: analyze picks an engine
// for each, prepare readies everything that can be readied without touching a
// target, and commit writes.

#ifndef HOOKKIT_PLAN_H
#define HOOKKIT_PLAN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "HookKitBase.h"
#include "HookKitRuntime.h"
#include "HookKitTargets.h"
#include "HookKitResults.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct hk_plan hk_plan_t;
typedef struct hk_domain hk_domain_t;
typedef struct hk_hook hk_hook_t;
typedef struct hk_installed_hook hk_installed_hook_t;
typedef struct hk_original_slot hk_original_slot_t;

typedef struct {
    HK_STRUCT_HEADER;

    const char *debug_label;  // optional; not used
} hk_plan_config_t;

typedef enum {
    HK_OPERATION_OPTIONAL = 0,
    HK_OPERATION_MANDATORY,
} hk_operation_role_t;

typedef enum {
    HK_COMPENSATION_NONE = 0,
    HK_COMPENSATION_BEST_EFFORT_REVERSIBLE_MEMBERS,
    HK_COMPENSATION_REQUIRE_REVERSIBLE_PREFIX,
} hk_compensation_policy_t;

// Hooks that belong together. With require_all_mandatory_prepared, none of them
// is committed unless every mandatory one could be prepared and its target has
// not changed since. Lower domain_order commits first.
typedef struct {
    HK_STRUCT_HEADER;

    const char *stable_domain_id;
    uint32_t domain_order;

    bool require_all_mandatory_prepared;
    // HookKit does not act on these two.
    bool prefer_reversible_before_irreversible;
    hk_compensation_policy_t compensation_policy;
} hk_domain_spec_t;

// hk_plan_add_hook copies everything this points at. It refuses a second hook
// with the same stable_hook_id or the same target: to hook a target twice, commit
// two plans one after the other.
typedef struct {
    HK_STRUCT_HEADER;

    const char *stable_hook_id;

    hk_target_kind_t target_kind;
    hk_target_spec_t target;

    void *replacement;

    hk_reachability_t required_reach;
    hk_reachability_t preferred_reach;

    hk_original_requirement_t original_requirement;
    hk_continuation_policy_t continuation_policy;

    hk_constraints_t constraints;
    hk_availability_t availability;

    hk_operation_role_t role;
    hk_domain_t *domain;

    // Within the domain, lower first. commit_after names hooks of this plan and
    // takes precedence over either order.
    uint32_t commit_order;
    const hk_hook_t *const *commit_after;
    size_t commit_after_count;
} hk_hook_spec_t;

// Only a draft accepts domains and hooks.
typedef enum {
    HK_PLAN_DRAFT = 0,
    HK_PLAN_ANALYZED,
    HK_PLAN_PREPARING,
    HK_PLAN_PREPARED,
    HK_PLAN_COMMITTING,
    HK_PLAN_COMMITTED,
    HK_PLAN_PARTIAL,
    HK_PLAN_FAILED,
    HK_PLAN_INVALIDATED,
    HK_PLAN_DISCARDED,
} hk_plan_state_t;

hk_status_t hk_plan_create(
    hk_runtime_t *runtime,
    const hk_plan_config_t *config,
    hk_plan_t **out_plan);

void hk_plan_release(hk_plan_t *plan);

hk_status_t hk_plan_define_domain(
    hk_plan_t *plan,
    const hk_domain_spec_t *spec,
    hk_domain_t **out_domain);

hk_status_t hk_plan_add_hook(
    hk_plan_t *plan,
    const hk_hook_spec_t *spec,
    hk_hook_t **out_hook);

// Reads, and allocates heap memory; nothing else in the process changes. Like the
// two steps after it, it can also return a report, to be released by the caller.
hk_status_t hk_plan_analyze(
    hk_plan_t *plan,
    hk_report_t **out_report);

// Does not touch any target, but may have the effects the requests do not forbid,
// such as loading a provider or allocating a trampoline.
hk_status_t hk_plan_prepare(
    hk_plan_t *plan,
    hk_report_t **out_report);

// Checks again before every write that the target is as it was prepared.
// HK_STATUS_OUT_OF_MEMORY means that nothing was written.
hk_status_t hk_plan_commit(
    hk_plan_t *plan,
    hk_report_t **out_report);

hk_plan_state_t hk_plan_state(const hk_plan_t *plan);

hk_status_t hk_hook_copy_result(
    const hk_hook_t *hook,
    hk_hook_result_t *out_result);

// Where the original of a hook that asks for one will be stored. Available as
// soon as the hook is added, so give it to the replacement before committing:
// it is filled before the replacement can be called. It loads as NULL until then,
// and again if the commit changed nothing; a non-NULL original does not prove
// that the hook is installed. A slot whose replacement may be in use is never
// freed, any other goes with its hook.
const hk_original_slot_t *hk_hook_original_slot(const hk_hook_t *hook);
void *hk_original_slot_load(const hk_original_slot_t *slot);

const hk_installed_hook_t *hk_hook_installed_handle(const hk_hook_t *hook);

hk_status_t hk_installed_hook_copy_result(
    const hk_installed_hook_t *installed,
    hk_hook_result_t *out_result);

#ifdef __cplusplus
}
#endif

#endif // HOOKKIT_PLAN_H
