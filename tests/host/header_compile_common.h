#ifndef HK_HEADER_COMPILE_COMMON_H
#define HK_HEADER_COMPILE_COMMON_H

#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include "../../include/HookKit/HookKit.h"
#ifdef __OBJC__
#include "../../include/HookKit/HookKitObjC.h"
#endif
#ifdef __cplusplus
#define HK_TEST_ASSERT static_assert
#else
#define HK_TEST_ASSERT _Static_assert
#endif

typedef struct { HK_STRUCT_HEADER; int x; } hk_test_struct_t;
HK_TEST_ASSERT(offsetof(hk_test_struct_t, struct_size) == 0, "struct_size first");
HK_TEST_ASSERT(offsetof(hk_test_struct_t, struct_version) == sizeof(uint32_t), "struct_version second");
HK_TEST_ASSERT(offsetof(hk_test_struct_t, x) == 2 * sizeof(uint32_t), "fields follow header");
HK_TEST_ASSERT(offsetof(hk_runtime_config_t, submit) == 2 * sizeof(uint32_t), "submit follows header");
HK_TEST_ASSERT(offsetof(hk_runtime_config_t, executor_context) == offsetof(hk_runtime_config_t, submit) + sizeof(hk_executor_submit_fn), "executor_context follows submit");
HK_TEST_ASSERT(offsetof(hk_runtime_config_t, diagnostic_callback) == offsetof(hk_runtime_config_t, executor_context) + sizeof(void *), "diagnostic_callback follows executor_context");
HK_TEST_ASSERT(offsetof(hk_runtime_config_t, diagnostic_context) == offsetof(hk_runtime_config_t, diagnostic_callback) + sizeof(hk_diagnostic_callback_fn), "diagnostic_context follows diagnostic_callback");
HK_TEST_ASSERT(offsetof(hk_runtime_config_t, install_context) == offsetof(hk_runtime_config_t, diagnostic_context) + sizeof(void *), "install_context follows diagnostic_context");
#if UINTPTR_MAX == UINT64_MAX
HK_TEST_ASSERT(sizeof(hk_runtime_config_t) == 48, "64-bit runtime config ABI size");
#elif UINTPTR_MAX == UINT32_MAX
HK_TEST_ASSERT(sizeof(hk_runtime_config_t) == 28, "32-bit runtime config ABI size");
#endif
HK_TEST_ASSERT(sizeof(hk_id_t) == 16, "hk_id_t ABI size");
HK_TEST_ASSERT(HK_STATUS_OK == 0, "status ABI");
HK_TEST_ASSERT(HK_TARGET_SWIFT_VTABLE == 4, "target ABI");
HK_TEST_ASSERT(HK_ORIGINAL_CALLABLE_CONTINUATION == 2, "original ABI");
HK_TEST_ASSERT(HK_CONTINUATION_FORBIDDEN == 2, "continuation ABI");
HK_TEST_ASSERT(HK_MUTATION_UNKNOWN == 3, "mutation ABI");
HK_TEST_ASSERT(HK_OUTCOME_INVALIDATED == 13, "outcome ABI");
HK_TEST_ASSERT(HK_REACH_EXACT_MEMORY == (1ull << 11), "reach ABI");
HK_TEST_ASSERT(HK_EFFECT_UNKNOWN_PROCESS_MUTATION == (1ull << 63), "effects ABI");
HK_TEST_ASSERT(HK_FORBID_UNKNOWN_COMMIT_EFFECTS == (1ull << 13), "constraints ABI");
HK_TEST_ASSERT(HK_ARTIFACT_UNKNOWN_PROCESS_MUTATION == 17, "artifact kind ABI");
HK_TEST_ASSERT(HK_ARTIFACT_OBSERVED_EXISTING == 11, "artifact state ABI");
HK_TEST_ASSERT(HK_BYTE_STORAGE_INLINE_AND_HASH == 3, "byte storage ABI");
HK_TEST_ASSERT(sizeof(((hk_byte_storage_t *)0)->sha256) == 32, "hash ABI");
HK_TEST_ASSERT(HK_PLAN_DISCARDED == 9, "plan ABI");
HK_TEST_ASSERT(HK_COMPENSATION_REQUIRE_REVERSIBLE_PREFIX == 2, "compensation ABI");
HK_TEST_ASSERT(HK_ARTIFACT_LOADED_PROVIDER_IMAGE == 10, "artifact ABI");
HK_TEST_ASSERT(HK_OBJC_ALLOW_INHERITED_OVERRIDE == 1, "inheritance ABI");
HK_TEST_ASSERT(HK_AVAILABILITY_DEFER_UNTIL_AVAILABLE == 2, "availability ABI");
HK_TEST_ASSERT(HK_ARTIFACT_MEMORY_PROTECTION_TRANSITION == 14, "artifact ABI");
HK_TEST_ASSERT(HK_MEMORY_KIND_DATA == 1, "memory ABI");
HK_TEST_ASSERT(HK_IMAGE_EXPLICIT_SET == 5, "image selector ABI");
HK_TEST_ASSERT(HK_ARTIFACT_FILE_MAPPING == 15, "artifact ABI");
#undef HK_TEST_ASSERT

static void exercise_swift_target(void) {
    hk_swift_target_t t = hk_swift_target_init();
    assert(t.struct_size == sizeof(hk_swift_target_t));
    assert(t.require_unique);
    assert(t.name_kind == HK_SWIFT_NAME_MANGLED_EXACT);
    assert(t.availability == HK_AVAILABILITY_REQUIRED_NOW);
}

#ifdef __OBJC__
static void exercise_objc_wrapper(void) {
    Class cls = (Class)0;
    SEL sel = (SEL)"hk_wrapper_selector";
    hk_objc_target_t inst = hk_objc_instance_method(cls, sel);
    assert(inst.method_kind == HK_OBJC_INSTANCE_METHOD);
    assert(inst.cls == (void *)cls && inst.sel == (void *)sel);
    assert(inst.struct_size == sizeof(hk_objc_target_t));
    assert(inst.inheritance_policy == HK_OBJC_LOCAL_METHOD_ONLY);
    assert(inst.availability == HK_AVAILABILITY_REQUIRED_NOW);
    hk_objc_target_t klass = hk_objc_class_method(cls, sel);
    assert(klass.method_kind == HK_OBJC_CLASS_METHOD);
    hk_objc_target_t named = hk_objc_target_make_named("NSString", "length", HK_OBJC_INSTANCE_METHOD);
    assert(named.cls == NULL && named.sel == NULL);
    assert(named.class_name && named.selector_name);
    hk_hook_spec_t spec;
    int replacement = 0;
    hk_objc_spec_init(&spec, "wrapper.hook", named, &replacement);
    assert(spec.target_kind == HK_TARGET_OBJC_METHOD);
    assert(spec.required_reach == HK_REACH_OBJC_DISPATCH);
    assert(spec.replacement == &replacement);
    assert(spec.target.objc.class_name == named.class_name);
    assert(spec.availability == named.availability);
    hk_objc_spec_init(NULL, "ignored", named, &replacement);
}
#endif
#endif
