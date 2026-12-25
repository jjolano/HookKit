#include "HKPlatformObjC.h"

#include <objc/runtime.h>

static void *get_class(void *ctx, const char *name) {
    (void)ctx;
    return (void *)objc_getClass(name);
}

static void *get_metaclass(void *ctx, void *cls) {
    (void)ctx;
    return (void *)object_getClass((id)cls);
}

static void *get_superclass(void *ctx, void *cls) {
    (void)ctx;
    return (void *)class_getSuperclass((Class)cls);
}

static void *register_selector(void *ctx, const char *name) {
    (void)ctx;
    return (void *)sel_registerName(name);
}

static void *get_instance_method(void *ctx, void *cls, void *sel) {
    (void)ctx;
    return (void *)class_getInstanceMethod((Class)cls, (SEL)sel);
}

static void *method_get_imp(void *ctx, void *method) {
    (void)ctx;
    return (void *)method_getImplementation((Method)method);
}

static const char *method_get_types(void *ctx, void *method) {
    (void)ctx;
    return method_getTypeEncoding((Method)method);
}

static void *replace_method(void *ctx, void *cls, void *sel, void *imp,
                            const char *types) {
    (void)ctx;
    return (void *)class_replaceMethod((Class)cls, (SEL)sel, (IMP)imp, types);
}

const hk_objc_runtime_t hk_platform_objc = {
    .get_class = get_class,
    .get_metaclass = get_metaclass,
    .get_superclass = get_superclass,
    .register_selector = register_selector,
    .get_instance_method = get_instance_method,
    .method_get_imp = method_get_imp,
    .method_get_types = method_get_types,
    .replace_method = replace_method,
};
