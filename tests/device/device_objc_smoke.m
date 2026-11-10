#import <HookKit/HookKit.h>
#import <HookKit/HookKitObjC.h>
#include <objc/message.h>
#include <stdio.h>

static int hk_original(id self, SEL selector) {
    (void)self;
    (void)selector;
    return 7;
}

static int hk_replacement(id self, SEL selector) {
    (void)self;
    (void)selector;
    return 42;
}

static int hk_deferred_original(id self, SEL selector) {
    (void)self;
    (void)selector;
    return 13;
}

static int hk_deferred_replacement(id self, SEL selector) {
    (void)self;
    (void)selector;
    return 99;
}

static int fail(const char *message) {
    fprintf(stderr, "HookKit ObjC smoke: FAIL: %s\n", message);
    return 1;
}

static int run_deferred_lifecycle_smoke(void) {
    const char *failure = NULL;
    hk_runtime_t *runtime = NULL;
    hk_plan_t *plan = NULL;
    hk_report_t *report = NULL;
    hk_artifact_snapshot_t *snapshot = NULL;
    Class deferred_class = Nil;
    SEL deferred_selector = NULL;
    id object = nil;
    int (*send_value)(id, SEL) = (int (*)(id, SEL))objc_msgSend;
    bool installed = false;

    if (hk_runtime_create(NULL, &runtime) != HK_STATUS_OK || !runtime) {
        failure = "deferred runtime create";
        goto done;
    }
    if (hk_plan_create(runtime, NULL, &plan) != HK_STATUS_OK) {
        failure = "deferred plan create";
        goto done;
    }

    hk_objc_target_t target = hk_objc_target_make_named(
        "HKDeferredDeviceSmokeObject", "hk_deferred_value",
        HK_OBJC_INSTANCE_METHOD);
    target.availability = HK_AVAILABILITY_DEFER_UNTIL_AVAILABLE;
    hk_hook_spec_t spec;
    hk_objc_spec_init(&spec, "device-objc-deferred", target,
                      (void *)hk_deferred_replacement);

    hk_hook_t *hook = NULL;
    if (hk_plan_add_hook(plan, &spec, &hook) != HK_STATUS_OK ||
        hk_plan_analyze(plan, NULL) != HK_STATUS_OK ||
        hk_plan_prepare(plan, NULL) != HK_STATUS_OK) {
        failure = "deferred prepare";
        goto done;
    }
    hk_hook_result_t result;
    if (hk_hook_copy_result(hook, &result) != HK_STATUS_OK ||
        result.outcome != HK_OUTCOME_PENDING) {
        failure = "deferred pending outcome";
        goto done;
    }

    hk_plan_release(plan);
    plan = NULL;
    if (hk_runtime_drain_pending(runtime, &report) != HK_STATUS_OK ||
        !report || hk_hook_copy_result(hook, &result) != HK_STATUS_OK ||
        result.outcome != HK_OUTCOME_PENDING) {
        failure = "deferred pending retry";
        goto done;
    }
    hk_report_release(report);
    report = NULL;

    Class super_class = objc_getClass("NSObject");
    deferred_selector = sel_registerName("hk_deferred_value");
    deferred_class = objc_allocateClassPair(
        super_class, "HKDeferredDeviceSmokeObject", 0);
    if (!super_class || !deferred_class || !deferred_selector ||
        !class_addMethod(deferred_class, deferred_selector,
                         (IMP)hk_deferred_original, "i@:")) {
        failure = "deferred class setup";
        goto done;
    }
    objc_registerClassPair(deferred_class);
    object = class_createInstance(deferred_class, 0);
    if (!object || send_value(object, deferred_selector) != 13 ||
        hk_runtime_drain_pending(runtime, &report) != HK_STATUS_OK || !report ||
        hk_report_copy_artifacts(report, &snapshot) != HK_STATUS_OK ||
        hk_artifact_snapshot_count(snapshot) != 1 ||
        send_value(object, deferred_selector) != 99) {
        failure = "deferred active retry";
        goto done;
    }
    installed = true;

done:
    if (installed) {
        class_replaceMethod(deferred_class, deferred_selector,
                            (IMP)hk_deferred_original, "i@:");
    }
    hk_artifact_snapshot_release(snapshot);
    hk_report_release(report);
    hk_plan_release(plan);
    hk_runtime_release(runtime);
    return failure ? fail(failure) : 0;
}

static int hk_entry_original(id self, SEL selector) {
    (void)self;
    (void)selector;
    volatile int value = 7;
    for (int i = 0; i < 4; i++) {
        value += 0;
    }
    return value;
}

static int hk_entry_replacement(id self, SEL selector) {
    (void)self;
    (void)selector;
    return 42;
}

static int run_entrypoint_smoke(void) {
    Class super_class = objc_getClass("NSObject");
    Class entry_class = objc_allocateClassPair(
        super_class, "HKEntryDeviceSmokeObject", 0);
    SEL selector = sel_registerName("hk_entry_value");
    if (!super_class || !entry_class || !selector ||
        !class_addMethod(entry_class, selector, (IMP)hk_entry_original, "i@:")) {
        return fail("entry class setup");
    }
    objc_registerClassPair(entry_class);
    id object = class_createInstance(entry_class, 0);
    int (*send_value)(id, SEL) = (int (*)(id, SEL))objc_msgSend;
    if (!object || send_value(object, selector) != 7) {
        return fail("entry baseline");
    }

    hk_runtime_t *runtime = NULL;
    hk_plan_t *plan = NULL;
    if (hk_runtime_create(NULL, &runtime) != HK_STATUS_OK ||
        hk_plan_create(runtime, NULL, &plan) != HK_STATUS_OK) {
        hk_plan_release(plan);
        hk_runtime_release(runtime);
        return fail("entry runtime");
    }

    // The runtime was created after every image loaded, so an explicit
    // refresh must be idempotent.
    uint32_t added = 1;
    if (hk_runtime_refresh_images(runtime, &added) != HK_STATUS_OK || added != 0) {
        hk_plan_release(plan);
        hk_runtime_release(runtime);
        return fail("image refresh idempotence");
    }

    hk_hook_spec_t spec;
    hk_objc_spec_init_entrypoint(
        &spec, "device-objc-entry",
        hk_objc_instance_method(entry_class, selector),
        (void *)hk_entry_replacement);

    hk_hook_t *hook = NULL;
    hk_report_t *report = NULL;
    hk_hook_result_t result;
    if (hk_plan_add_hook(plan, &spec, &hook) != HK_STATUS_OK ||
        hk_plan_analyze(plan, NULL) != HK_STATUS_OK ||
        hk_plan_prepare(plan, NULL) != HK_STATUS_OK ||
        hk_hook_copy_result(hook, &result) != HK_STATUS_OK) {
        hk_plan_release(plan);
        hk_runtime_release(runtime);
        return fail("entry prepare call");
    }
    if (result.outcome != HK_OUTCOME_PREPARED ||
        (result.continuation.kind != HK_CONTINUATION_KIND_DYNAMIC &&
         result.continuation.kind != HK_CONTINUATION_KIND_STATIC)) {
        fprintf(stderr,
                "HookKit ObjC smoke: entry prepare outcome=%d mutation=%d "
                "engine=%.*s error=%.*s\n",
                result.outcome, result.mutation,
                (int)result.diagnostic_engine_id.length,
                result.diagnostic_engine_id.data ? result.diagnostic_engine_id.data : "",
                (int)result.error_message.length,
                result.error_message.data ? result.error_message.data : "");
        hk_plan_release(plan);
        hk_runtime_release(runtime);
        return fail("entry prepare");
    }

    Method method = class_getInstanceMethod(entry_class, selector);
    if (!method || method_getImplementation(method) != (IMP)hk_entry_original) {
        hk_plan_release(plan);
        hk_runtime_release(runtime);
        return fail("entry mutated metadata during prepare");
    }

    if (hk_plan_commit(plan, &report) != HK_STATUS_OK ||
        hk_hook_copy_result(hook, &result) != HK_STATUS_OK ||
        result.outcome != HK_OUTCOME_ACTIVE ||
        method_getImplementation(method) != (IMP)hk_entry_original ||
        send_value(object, selector) != 42) {
        hk_report_release(report);
        hk_plan_release(plan);
        hk_runtime_release(runtime);
        return fail("entry commit");
    }

    // Direct IMP calls bypass objc_msgSend; they must hit the same entry hook.
    IMP direct = method_getImplementation(method);
    if (((int (*)(id, SEL))direct)(object, selector) != 42) {
        hk_report_release(report);
        hk_plan_release(plan);
        hk_runtime_release(runtime);
        return fail("direct IMP call");
    }
    if (result.continuation.address != 0 &&
        ((int (*)(id, SEL))result.continuation.address)(object, selector) != 7) {
        hk_report_release(report);
        hk_plan_release(plan);
        hk_runtime_release(runtime);
        return fail("entry continuation");
    }

    hk_report_release(report);
    hk_plan_release(plan);
    hk_runtime_release(runtime);
    return 0;
}

static int hk_slot_target(id self, SEL selector) {
    (void)self;
    (void)selector;
    volatile int value = 11;
    for (int i = 0; i < 4; i++) {
        value += 0;
    }
    return value;
}

static int hk_slot_replacement(id self, SEL selector) {
    (void)self;
    (void)selector;
    return 77;
}

// Slot 0 is the conformance descriptor; the requirement helper starts at
// slot 1. This is the resolver + relocating-entry composition, not a table
// write.
static const void *g_witness_table[2] = {
    (const void *)0x1,
    (const void *)hk_slot_target,
};

static int run_slot_entry_smoke(void) {
    void *implementation = NULL;
    if (hk_swift_witness_entry(g_witness_table, 0, false, &implementation) !=
            HK_STATUS_OK ||
        implementation != (void *)hk_slot_target) {
        return fail("witness slot resolution");
    }

    void *direct_slot = (void *)hk_slot_target;
    if (hk_resolve_function_slot((const void *const *)&direct_slot,
                                 HK_FUNCTION_SLOT_CODE, &implementation) !=
            HK_STATUS_OK ||
        implementation != (void *)hk_slot_target) {
        return fail("direct slot resolution");
    }

    hk_hook_spec_t spec;
    if (!hk_resolved_entry_spec_init(&spec, "device-slot-entry",
                                     implementation,
                                     (void *)hk_slot_replacement)) {
        return fail("slot spec init");
    }

    hk_runtime_t *runtime = NULL;
    hk_plan_t *plan = NULL;
    hk_report_t *report = NULL;
    hk_hook_t *hook = NULL;
    hk_hook_result_t result;
    if (hk_runtime_create(NULL, &runtime) != HK_STATUS_OK ||
        hk_plan_create(runtime, NULL, &plan) != HK_STATUS_OK ||
        hk_plan_add_hook(plan, &spec, &hook) != HK_STATUS_OK ||
        hk_plan_analyze(plan, NULL) != HK_STATUS_OK ||
        hk_plan_prepare(plan, NULL) != HK_STATUS_OK ||
        hk_plan_commit(plan, &report) != HK_STATUS_OK ||
        hk_hook_copy_result(hook, &result) != HK_STATUS_OK ||
        result.outcome != HK_OUTCOME_ACTIVE ||
        ((int (*)(id, SEL))implementation)(nil, NULL) != 77) {
        hk_report_release(report);
        hk_plan_release(plan);
        hk_runtime_release(runtime);
        return fail("slot entry hook");
    }
    if (result.continuation.address == 0 ||
        ((int (*)(id, SEL))result.continuation.address)(nil, NULL) != 11) {
        hk_report_release(report);
        hk_plan_release(plan);
        hk_runtime_release(runtime);
        return fail("slot continuation");
    }

    hk_report_release(report);
    hk_plan_release(plan);
    hk_runtime_release(runtime);
    return 0;
}

int main(void) {
    Class super_class = objc_getClass("NSObject");
    if (!super_class) {
        return fail("NSObject lookup");
    }
    Class smoke_class = objc_allocateClassPair(super_class, "HKDeviceSmokeObject", 0);
    SEL selector = sel_registerName("hk_value");
    if (!smoke_class || !selector ||
        !class_addMethod(smoke_class, selector, (IMP)hk_original, "i@:")) {
        return fail("class setup");
    }
    objc_registerClassPair(smoke_class);
    id object = class_createInstance(smoke_class, 0);
    int (*send_value)(id, SEL) = (int (*)(id, SEL))objc_msgSend;
    if (!object || send_value(object, selector) != 7) {
        return fail("baseline method result");
    }

    hk_runtime_t *runtime = NULL;
    if (hk_runtime_create(NULL, &runtime) != HK_STATUS_OK) {
        return fail("runtime create");
    }

    hk_plan_t *plan = NULL;
    if (hk_plan_create(runtime, NULL, &plan) != HK_STATUS_OK) {
        hk_runtime_release(runtime);
        return fail("plan create");
    }

    hk_hook_spec_t spec;
    hk_objc_spec_init(&spec, "device-objc", hk_objc_instance_method(
        smoke_class, selector),
        (void *)hk_replacement);

    hk_hook_t *hook = NULL;
    if (hk_plan_add_hook(plan, &spec, &hook) != HK_STATUS_OK) {
        hk_plan_release(plan);
        hk_runtime_release(runtime);
        return fail("hook add");
    }

    hk_report_t *report = NULL;
    hk_hook_result_t result;
    if (hk_plan_analyze(plan, &report) != HK_STATUS_OK) {
        hk_plan_release(plan);
        hk_runtime_release(runtime);
        return fail("analyze");
    }
    hk_report_release(report);
    if (hk_hook_copy_result(hook, &result) != HK_STATUS_OK ||
        result.outcome != HK_OUTCOME_ANALYZED) {
        hk_plan_release(plan);
        hk_runtime_release(runtime);
        return fail("objc route");
    }

    if (hk_plan_prepare(plan, &report) != HK_STATUS_OK) {
        hk_plan_release(plan);
        hk_runtime_release(runtime);
        return fail("prepare");
    }
    hk_report_release(report);
    if (hk_hook_copy_result(hook, &result) != HK_STATUS_OK ||
        result.outcome != HK_OUTCOME_PREPARED) {
        hk_plan_release(plan);
        hk_runtime_release(runtime);
        return fail("objc preparation");
    }

    if (hk_plan_commit(plan, &report) != HK_STATUS_OK) {
        hk_plan_release(plan);
        hk_runtime_release(runtime);
        return fail("commit");
    }
    hk_report_release(report);
    if (send_value(object, selector) != 42) {
        hk_plan_release(plan);
        hk_runtime_release(runtime);
        return fail("replacement dispatch");
    }

    hk_plan_release(plan);
    hk_runtime_release(runtime);

    // Each attempt outlives the previous plan's cached target key. The stale
    // head attempt must fail without writing, proving ownership was retained.
    for (int attempt = 0; attempt < 3; attempt++) {
        bool stale = attempt == 1;
        if (attempt > 0) {
            class_replaceMethod(smoke_class, selector,
                                stale ? (IMP)hk_replacement : (IMP)hk_deferred_replacement,
                                "i@:");
        }
        runtime = NULL;
        plan = NULL;
        hk_objc_spec_init(&spec, "device-objc-ownership",
                          hk_objc_instance_method(smoke_class, selector),
                          attempt == 0 ? (void *)hk_deferred_replacement : (void *)hk_original);
        spec.original_requirement = HK_ORIGINAL_DIRECT_PREDECESSOR;
        if (hk_runtime_create(NULL, &runtime) != HK_STATUS_OK ||
            hk_plan_create(runtime, NULL, &plan) != HK_STATUS_OK ||
            hk_plan_add_hook(plan, &spec, &hook) != HK_STATUS_OK ||
            hk_plan_analyze(plan, NULL) != HK_STATUS_OK ||
            hk_plan_prepare(plan, NULL) != HK_STATUS_OK ||
            hk_plan_commit(plan, NULL) != HK_STATUS_OK ||
            hk_hook_copy_result(hook, &result) != HK_STATUS_OK) {
            return fail("ownership lifecycle");
        }
        void *original = hk_original_slot_load(hk_hook_original_slot(hook));
        bool valid = stale
            ? result.outcome == HK_OUTCOME_FAILED_SAFE &&
              result.mutation == HK_MUTATION_NONE && send_value(object, selector) == 42
            : result.outcome == HK_OUTCOME_ACTIVE && original &&
              ((int (*)(id, SEL))original)(object, selector) == (attempt == 0 ? 42 : 99) &&
              send_value(object, selector) == (attempt == 0 ? 99 : 7);
        hk_plan_release(plan);
        hk_runtime_release(runtime);
        if (!valid) {
            return fail("ownership chain or stale-head rejection");
        }
    }
    puts("HookKit ObjC ownership: PASS (2 chains after teardown, 1 stale-head rejection)");
    if (run_deferred_lifecycle_smoke() != 0) {
        return 1;
    }
    if (run_entrypoint_smoke() != 0) {
        return 1;
    }
    if (run_slot_entry_smoke() != 0) {
        return 1;
    }
    printf("HookKit ObjC smoke: PASS\n");
    return 0;
}
