// Objective-C method engine: replaces the implementation objc_msgSend finds for
// a selector. Calls that already hold the IMP are unaffected.

#ifndef HK_ENGINES_OBJC_H
#define HK_ENGINES_OBJC_H

#include "../core/HKEngineInternal.h"

// Reported to callers as error codes.
typedef enum {
    HK_OBJC_OK = 0,
    HK_OBJC_INVALID_ARGUMENT,
    HK_OBJC_CLASS_NOT_FOUND,
    HK_OBJC_METHOD_NOT_FOUND,
    HK_OBJC_INHERITED_REFUSED,
    HK_OBJC_NO_IMPLEMENTATION,
    // The target is absent and the request allows that.
    HK_OBJC_NOT_APPLICABLE,
} hk_objc_status_t;

// The libobjc calls the engine makes. Hosts without libobjc supply their own.
typedef struct {
    void *(*get_class)(void *ctx, const char *name);           // objc_getClass
    void *(*get_metaclass)(void *ctx, void *cls);              // object_getClass
    void *(*get_superclass)(void *ctx, void *cls);             // class_getSuperclass
    void *(*register_selector)(void *ctx, const char *name);   // sel_registerName
    // class_getInstanceMethod: searches ancestors too; NULL for a NULL class.
    void *(*get_instance_method)(void *ctx, void *cls, void *sel);
    void *(*method_get_imp)(void *ctx, void *method);          // method_getImplementation
    const char *(*method_get_types)(void *ctx, void *method);  // method_getTypeEncoding
    // class_replaceMethod: returns the IMP it replaced, or NULL when it added an
    // override over an inherited method.
    void *(*replace_method)(void *ctx, void *cls, void *sel, void *imp,
                            const char *types);
    void *ctx;
} hk_objc_runtime_t;

typedef struct {
    void *cls;  // the metaclass for a class method
    void *sel;
    void *original_imp;
    const char *types;
    // False when an ancestor implements the method, in which case replacing it
    // adds an override that cannot be cleanly removed again.
    bool is_local;
} hk_objc_plan_t;

hk_objc_status_t hk_objc_prepare(const hk_objc_runtime_t *runtime,
                                 const hk_objc_target_t *target,
                                 hk_objc_plan_t *out_plan);

// Fills the diagnostic for a status hk_objc_prepare returned.
hk_prepare_result_t hk_objc_prepare_result(hk_objc_status_t status,
                                           hk_prepare_diag_t *diag);

// True while the method still resolves to the captured IMP and that IMP is the
// predecessor `expected` names.
bool hk_objc_revalidate(const hk_objc_runtime_t *runtime, const hk_objc_plan_t *plan,
                        const hk_predecessor_t *expected);

// Publishes the original to the sink before replacing.
hk_mutation_state_t hk_objc_commit(const hk_objc_runtime_t *runtime,
                                   const hk_objc_plan_t *plan, void *replacement,
                                   hk_artifact_sink_t *sink);

// Registered with a hk_objc_runtime_t as its context.
extern const hk_engine_vtable_t hk_objc_engine;

#endif // HK_ENGINES_OBJC_H
