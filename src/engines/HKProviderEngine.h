// Provider engine: asks another hooking library to patch a function's entry.
// The lifecycle is the same for every library; HK_PROVIDER descriptors state how
// each behaves and src/platform supplies the calls into it.

#ifndef HK_ENGINES_PROVIDER_H
#define HK_ENGINES_PROVIDER_H

#include "HKRelocInlineEngine.h"

// What a library's documentation or source establishes about its hook call.
typedef struct {
    hk_engine_vtable_t engine;
    const char *mechanism_id;  // the function called
    // Entry bytes that must be unchanged between preparation and the call.
    size_t inspected_window;
    // The most the library can overwrite, or 0 when it hands over the original
    // before its patch goes live. One that reports the original too late to be
    // published safely gets none asked of it: HookKit relocates this many bytes
    // itself instead.
    size_t late_original_window;
} hk_provider_t;

extern const hk_provider_t hk_provider_dobby;
extern const hk_provider_t hk_provider_gum;
extern const hk_provider_t hk_provider_ellekit;
// Substitute, or Cydia Substrate.
extern const hk_provider_t hk_provider_substitute;

// Effects of loading a provider's image.
#define HK_PROVIDER_ACTIVATION_EFFECTS \
    (HK_EFFECT_PROVIDER_IMAGE_LOAD | \
     HK_EFFECT_PROVIDER_ACTIVATION | \
     HK_EFFECT_UNKNOWN_PROCESS_MUTATION)

// The calls into one library. All but `hook` are optional.
typedef struct {
    // Read-only; false drops the provider from routing.
    bool (*available)(void *ctx);
    // Read-only; whether the library can patch `target` at all.
    bool (*validate)(void *ctx, uintptr_t target, void *replacement,
                     hk_prepare_diag_t *out_diag);
    // Loads the library. Must not touch the target.
    bool (*activate)(void *ctx, hk_prepare_diag_t *out_diag);
    // Zero only when the library reports success. `out_original` is NULL for a
    // library that publishes it too late; HookKit then builds its own.
    int (*hook)(void *ctx, void *target, void *replacement, void **out_original);
    bool (*verify)(void *ctx, void *target, void *replacement);
    // Copies entry bytes from an address `validate` does not prove readable.
    bool (*read)(void *ctx, uintptr_t target, uint8_t *out, size_t size);
    void *ctx;
} hk_provider_calls_t;

typedef struct {
    const hk_provider_t *provider;
    hk_provider_calls_t calls;
    const hk_image_catalog_t *catalog;  // optional; enforces expected_image/_uuid
    hk_reloc_pages_t pages;             // used with a late_original_window
} hk_provider_engine_ctx_t;

#endif // HK_ENGINES_PROVIDER_H
