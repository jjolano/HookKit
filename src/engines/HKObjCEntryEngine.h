// Objective-C entry engine: patches the entry of the IMP a class and selector
// resolve to, which also catches calls that bypass objc_msgSend. Method
// metadata is left alone.

#ifndef HK_ENGINES_OBJC_ENTRY_H
#define HK_ENGINES_OBJC_ENTRY_H

#include "HKObjCEngine.h"
#include "HKRelocInlineEngine.h"

typedef struct {
    const hk_objc_runtime_t *runtime;
    hk_reloc_engine_ctx_t *reloc;
} hk_objc_entry_engine_ctx_t;

extern const hk_engine_vtable_t hk_objc_entry_engine;

// For requests that forbid new executable memory; `reloc` must be a context fit
// for hk_static_inline_engine.
extern const hk_engine_vtable_t hk_objc_entry_static_engine;

#endif // HK_ENGINES_OBJC_ENTRY_H
