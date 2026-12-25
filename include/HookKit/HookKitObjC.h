// Builds Objective-C targets from real Class and SEL values. HookKit.h does not
// include this: import it where you use it.

#ifndef HOOKKIT_OBJC_H
#define HOOKKIT_OBJC_H

#if !defined(__OBJC__)
#error "HookKitObjC.h requires Objective-C. Plain C callers should use HookKitTargets.h and its void*-typed cls/sel fields directly."
#endif

#include <objc/runtime.h>
#include <string.h>

#include "HookKitBase.h"
#include "HookKitTargets.h"
#include "HookKitResults.h"
#include "HookKitPlan.h"

#ifdef __cplusplus
extern "C" {
#endif

// Both constructors choose the strict policies: only a method the class itself
// implements, and it has to exist now. Change the fields for anything else.
static inline hk_objc_target_t hk_objc_target_make(Class cls, SEL sel,
                                                   hk_objc_method_kind_t kind) {
    hk_objc_target_t t;
    memset(&t, 0, sizeof(t));
    t.struct_size = sizeof(t);
    t.struct_version = HK_ABI_VERSION_3_0;
    #if defined(__has_feature)
    #if __has_feature(objc_arc)
    t.cls = (__bridge void *)cls;
    #else
    t.cls = (void *)cls;
    #endif
    #else
    t.cls = (void *)cls;
    #endif
    t.sel = (void *)sel;
    t.method_kind = kind;
    t.inheritance_policy = HK_OBJC_LOCAL_METHOD_ONLY;
    t.availability = HK_AVAILABILITY_REQUIRED_NOW;
    return t;
}

// For a class that may not be loaded yet: looked up during preparation. The
// strings must last until the target has been added to a plan.
static inline hk_objc_target_t hk_objc_target_make_named(const char *class_name,
                                                         const char *selector_name,
                                                         hk_objc_method_kind_t kind) {
    hk_objc_target_t t;
    memset(&t, 0, sizeof(t));
    t.struct_size = sizeof(t);
    t.struct_version = HK_ABI_VERSION_3_0;
    t.class_name = class_name;
    t.selector_name = selector_name;
    t.method_kind = kind;
    t.inheritance_policy = HK_OBJC_LOCAL_METHOD_ONLY;
    t.availability = HK_AVAILABILITY_REQUIRED_NOW;
    return t;
}

static inline hk_objc_target_t hk_objc_instance_method(Class cls, SEL sel) {
    return hk_objc_target_make(cls, sel, HK_OBJC_INSTANCE_METHOD);
}
static inline hk_objc_target_t hk_objc_class_method(Class cls, SEL sel) {
    return hk_objc_target_make(cls, sel, HK_OBJC_CLASS_METHOD);
}

// Lets an inherited method be hooked, by adding an override to the class. Logos
// code gets this from %config hook_inheritance=allow_inherited together with
// __attribute__((annotate("hookkit:allow_inherited"))) on the method.
static inline void hk_objc_target_allow_inherited(hk_objc_target_t *t) {
    if (t) t->inheritance_policy = HK_OBJC_ALLOW_INHERITED_OVERRIDE;
}

static inline void hk_objc_spec_init(hk_hook_spec_t *out_spec,
                                     const char *stable_hook_id,
                                     hk_objc_target_t target,
                                     void *replacement) {
    if (!out_spec) {
        return;
    }
    memset(out_spec, 0, sizeof(*out_spec));
    out_spec->struct_size = sizeof(*out_spec);
    out_spec->struct_version = HK_ABI_VERSION_3_0;
    out_spec->stable_hook_id = stable_hook_id;
    out_spec->target_kind = HK_TARGET_OBJC_METHOD;
    out_spec->target.objc = target;
    out_spec->replacement = replacement;
    out_spec->required_reach = HK_REACH_OBJC_DISPATCH;
    out_spec->availability = target.availability;
    out_spec->role = HK_OPERATION_MANDATORY;
}

// Hooks the implementation instead of the method, which also covers calls that do
// not go through objc_msgSend, but affects every method sharing the
// implementation. Inherited methods are always refused, since the ancestor's other
// subclasses would be hooked too: target the ancestor if that is what you want.
static inline void hk_objc_spec_init_entrypoint(hk_hook_spec_t *out_spec,
                                                const char *stable_hook_id,
                                                hk_objc_target_t target,
                                                void *replacement) {
    hk_objc_spec_init(out_spec, stable_hook_id, target, replacement);
    if (!out_spec) {
        return;
    }
    out_spec->required_reach = HK_REACH_ENTRYPOINT;
    out_spec->preferred_reach = HK_REACH_ENTRYPOINT;
    out_spec->original_requirement = HK_ORIGINAL_CALLABLE_CONTINUATION;
    out_spec->continuation_policy = HK_CONTINUATION_ANY;
}

#ifdef __cplusplus
}
#endif

#endif // HOOKKIT_OBJC_H
