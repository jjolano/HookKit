#include "header_compile_common.h"

static hk_artifact_mapping_t make_sample_artifact_mapping(void) {
    hk_artifact_mapping_t mapping;
    mapping.struct_size = sizeof(mapping);
    mapping.struct_version = HK_ABI_VERSION_3_0;
    mapping.mapping_id = hk_id_t{0, 0};
    mapping.kind = HK_MAPPING_ANONYMOUS;
    mapping.base = 0x2000;
    mapping.size = 0x1000;
    mapping.protection = hk_vm_protection_t{true, false, true};
    return mapping;
}

static hk_domain_spec_t make_sample_domain(void) {
    hk_domain_spec_t domain;
    domain.struct_size = sizeof(domain);
    domain.struct_version = HK_ABI_VERSION_3_0;
    domain.stable_domain_id = "test.domain";
    domain.domain_order = 0;
    domain.require_all_mandatory_prepared = true;
    domain.prefer_reversible_before_irreversible = true;
    domain.compensation_policy = HK_COMPENSATION_BEST_EFFORT_REVERSIBLE_MEMBERS;
    return domain;
}

int main() {
    exercise_swift_target();
    hk_domain_spec_t domain = make_sample_domain();
    hk_artifact_mapping_t mapping = make_sample_artifact_mapping();
    hk_runtime_config_t config;
    config.struct_size = sizeof(config);
    config.struct_version = HK_ABI_VERSION_3_0;
    config.submit = nullptr;
    config.executor_context = nullptr;
    config.diagnostic_callback = nullptr;
    config.diagnostic_context = nullptr;
    config.install_context = HK_INSTALL_CONTEXT_EARLY_PROCESS;

    (void)domain;
    (void)mapping;
    (void)config;
    return 0;
}
