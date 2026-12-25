#include "header_compile_common.h"

static hk_artifact_t make_sample_artifact(void) {
    hk_artifact_t artifact;
    memset(&artifact, 0, sizeof(artifact));
    artifact.struct_size = sizeof(artifact);
    artifact.struct_version = HK_ABI_VERSION_3_0;
    artifact.kind = HK_ARTIFACT_IMPORT_SLOT;
    artifact.state = HK_ARTIFACT_COMMITTED;
    artifact.effects = HK_EFFECT_IMPORT_MUTATION;
    artifact.original_bytes.representation = HK_BYTE_STORAGE_HASH;
    artifact.original_bytes.length = 8;
    return artifact;
}

static hk_hook_spec_t make_sample_spec(void) {
    hk_hook_spec_t spec;
    spec.struct_size = sizeof(spec);
    spec.struct_version = HK_ABI_VERSION_3_0;
    spec.stable_hook_id = "test.sample";
    spec.target_kind = HK_TARGET_FUNCTION_SYMBOL;
    spec.target.symbol.struct_size = sizeof(spec.target.symbol);
    spec.target.symbol.struct_version = HK_ABI_VERSION_3_0;
    spec.target.symbol.name = "getpid";
    spec.target.symbol.name_convention = HK_SYMBOL_NAME_C;
    spec.replacement = NULL;
    spec.required_reach = HK_REACH_EXISTING_IMPORTS;
    spec.preferred_reach = 0;
    spec.original_requirement = HK_ORIGINAL_NONE;
    spec.continuation_policy = HK_CONTINUATION_ANY;
    spec.constraints = 0;
    spec.availability = HK_AVAILABILITY_REQUIRED_NOW;
    spec.role = HK_OPERATION_MANDATORY;
    spec.domain = NULL;
    spec.commit_order = 0;
    spec.commit_after = NULL;
    spec.commit_after_count = 0;
    return spec;
}

static bool backend_enumerator(void *context, hk_string_view_t backend_id,
                               hk_string_view_t display_name) {
    (void)context;
    (void)display_name;
    return backend_id.data != NULL;
}

int main(void) {
    exercise_swift_target();
    hk_hook_spec_t spec = make_sample_spec();
    hk_artifact_t artifact = make_sample_artifact();
    hk_task_fn task_fn = NULL;
    hk_executor_submit_fn submit = NULL;
    hk_diagnostic_callback_fn diagnostic = NULL;
    hk_runtime_config_t config = {
        .struct_size = sizeof(hk_runtime_config_t),
        .struct_version = HK_ABI_VERSION_3_0,
        .submit = submit,
        .diagnostic_callback = diagnostic,
        .install_context = HK_INSTALL_CONTEXT_EARLY_PROCESS,
    };
    hk_backend_enumerator_fn enumerate = backend_enumerator;
    (void)spec;
    (void)artifact;
    (void)config;
    (void)task_fn;
    (void)enumerate;
    return 0;
}
