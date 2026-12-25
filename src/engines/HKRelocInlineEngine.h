// Relocating inline engine: overwrites a function's entry with a branch and
// keeps the displaced instructions callable in a trampoline.

#ifndef HK_ENGINES_RELOC_INLINE_H
#define HK_ENGINES_RELOC_INLINE_H

#include "../native/hk_arm64.h"
#include "HKEngineCommon.h"

// The longest entry span a caller can have relocated, and the buffer that
// holds its trampoline: a thunk, the relocated instructions, a jump back.
#define HK_RELOC_MAX_PATCH HK_A64_MAX_BRANCH_BYTES
#define HK_RELOC_THUNK_BYTES HK_A64_MAX_BRANCH_BYTES
#define HK_RELOC_BODY_BYTES (HK_RELOC_MAX_PATCH / 4u * HK_A64_MAX_RELOC_BYTES + \
                             HK_A64_MAX_BRANCH_BYTES)
#define HK_RELOC_PAGE_BYTES (HK_RELOC_THUNK_BYTES + HK_RELOC_BODY_BYTES)

// Reported to callers as error codes.
typedef enum {
    HK_RELOC_OK = 0,
    HK_RELOC_INVALID_ARGUMENT = 1,
    HK_RELOC_MISALIGNED = 2,
    // A displaced instruction returns or branches away, so the relocated copy
    // would never reach the jump back.
    HK_RELOC_TARGET_TOO_SHORT = 3,
    HK_RELOC_TRAP_STUB = 4,
    HK_RELOC_PRECONDITION_FAILED = 5,
    HK_RELOC_UNRELOCATABLE = 6,
    HK_RELOC_NO_TRAMPOLINE = 7,
    HK_RELOC_NON_ATOMIC = HK_ENGINE_DIAG_NON_ATOMIC_PATCH,
} hk_reloc_status_t;

// Where trampolines live. A trampoline is built while its page is writable and
// only then made executable: iOS refuses to execute a page that is both.
typedef struct {
    // Writable memory for `size` bytes, preferably within a B's reach of
    // `near`. Returns 0 on failure, else fills the mapping's kind, base and
    // size with the whole backing extent.
    uintptr_t (*alloc)(void *ctx, size_t size, uintptr_t near,
                       hk_artifact_mapping_t *mapping);
    bool (*seal)(void *ctx, uintptr_t page, size_t size);
    // Only ever called for a page no entry patch can have reached.
    void (*free_page)(void *ctx, uintptr_t page, size_t size);
    void *ctx;
} hk_reloc_pages_t;

typedef struct {
    uintptr_t target;
    size_t span;
    uint8_t displaced[HK_RELOC_MAX_PATCH];
    uintptr_t page;            // starts with the thunk, when there is one
    uintptr_t original_entry;  // unsigned; call it to run the original
    hk_artifact_mapping_t mapping;
} hk_reloc_continuation_t;

// Relocates the first `span` bytes of `target` into a sealed trampoline without
// touching the target. A non-zero `thunk_to` also puts a branch to it at the
// start of the page. `expected` optionally pins the entry's bytes.
hk_reloc_status_t hk_reloc_build_continuation(uintptr_t target, size_t span,
                                              const uint8_t *expected,
                                              size_t expected_size,
                                              uintptr_t thunk_to,
                                              const hk_reloc_pages_t *pages,
                                              hk_reloc_continuation_t *out);
void hk_reloc_free_continuation(const hk_reloc_continuation_t *continuation,
                                const hk_reloc_pages_t *pages);
hk_continuation_info_t hk_reloc_describe_continuation(
    const hk_reloc_continuation_t *continuation);
// `mechanism_id` is optional.
void hk_reloc_record_continuation(hk_artifact_sink_t *sink,
                                  const hk_reloc_continuation_t *continuation,
                                  const char *mechanism_id);
// The effect of the continuation's backing: a static slot or new executable memory.
hk_effects_t hk_reloc_continuation_effect(const hk_reloc_continuation_t *continuation);

typedef struct {
    hk_reloc_continuation_t continuation;
    void *replacement;
    uint32_t patch;
    bool activated;  // the entry may branch here, so the page is permanent
} hk_reloc_plan_t;

// `replacement` may be signed. The entry branches to it directly when it is
// within a B's reach, else through the trampoline page's thunk.
hk_reloc_status_t hk_reloc_prepare(uintptr_t target, void *replacement,
                                   const uint8_t *expected, size_t expected_size,
                                   const hk_reloc_pages_t *pages,
                                   hk_reloc_plan_t *out_plan);

bool hk_reloc_revalidate(const hk_reloc_plan_t *plan);

hk_mutation_state_t hk_reloc_commit(hk_reloc_plan_t *plan,
                                    hk_engine_write_fn write, void *write_ctx,
                                    hk_artifact_sink_t *sink);

typedef struct {
    hk_reloc_pages_t pages;
    hk_engine_write_fn write;
    void *write_ctx;
    const hk_image_catalog_t *catalog;  // optional; enforces expected_image/_uuid
} hk_reloc_engine_ctx_t;

// Backing may come from the static pool or from new executable memory.
#define HK_RELOC_DYNAMIC_EFFECTS \
    (HK_EFFECT_STATIC_CONTINUATION_USE | HK_EFFECT_EXECUTABLE_ALLOCATION)

extern const hk_engine_vtable_t hk_reloc_inline_engine;

// The same engine for requests that forbid new executable memory. Its context's
// `alloc` must only ever hand out memory that was executable at load, since
// that is what these capabilities promise.
extern const hk_engine_vtable_t hk_static_inline_engine;

#endif // HK_ENGINES_RELOC_INLINE_H
