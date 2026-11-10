// Objective-C entry wrapper: resolves a class/selector to its IMP and routes
// that implementation entry through the relocating-inline engine. It does not
// call class_replaceMethod, so direct calls that bypass objc_msgSend are
// covered too. A request opts in by requiring ENTRYPOINT | OBJC_DISPATCH;
// the metadata-only "objc" engine remains the route for OBJC_DISPATCH alone.

#ifndef HK_ENGINES_OBJC_ENTRY_VTABLE_H
#define HK_ENGINES_OBJC_ENTRY_VTABLE_H

#include "../core/HKEngineInternal.h"
#include "HKObjCEngine.h"
#include "HKRelocInlineVtable.h"

#ifdef __cplusplus
extern "C" {
#endif

// Registered as the engine context. Caller-owned and not copied. The inner
// vtable is one of hk_reloc_inline_vtable() or hk_static_inline_vtable();
// `reloc` must be configured consistently with it.
typedef struct {
    hk_objc_runtime_t runtime;
    hk_reloc_engine_ctx_t reloc;
    const hk_engine_vtable_t *inner;
} hk_objc_entry_engine_ctx_t;

// Dynamic executable-page variant. Register after the plain objc engine so an
// OBJC_DISPATCH-only request still takes the cheaper metadata route.
const hk_engine_vtable_t *hk_objc_entry_vtable(void);

// Static-continuation variant for requests forbidding dynamic executable
// memory. Register after the dynamic variant and after the static inline
// engine has been configured.
const hk_engine_vtable_t *hk_objc_entry_static_vtable(void);

#ifdef __cplusplus
}
#endif

#endif // HK_ENGINES_OBJC_ENTRY_VTABLE_H
