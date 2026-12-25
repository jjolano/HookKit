// Which engines an iOS runtime has, in the order routing prefers them.

#include <Availability.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/sysctl.h>

#include "../core/HKRuntimeInternal.h"
#include "../engines/HKInlineEngine.h"
#include "../engines/HKMemoryEngine.h"
#include "../engines/HKObjCEntryEngine.h"
#include "../engines/HKProviderEngine.h"
#include "../engines/HKRebindEngine.h"
#include "../native/hk_native.h"
#include "HKPlatformObjC.h"
#include "HKPlatformPages.h"
#include "HKPlatformProviders.h"

struct hk_platform {
    hk_rebind_engine_ctx_t rebind;
    hk_memory_engine_ctx_t memory;
    hk_inline_engine_ctx_t terminal;
    hk_reloc_engine_ctx_t relocating;
    hk_reloc_engine_ctx_t relocating_static;
    hk_objc_entry_engine_ctx_t objc_entry;
    hk_objc_entry_engine_ctx_t objc_entry_static;
    hk_provider_engine_ctx_t dobby;
    hk_provider_engine_ctx_t gum;
    hk_provider_engine_ctx_t ellekit;
    hk_provider_engine_ctx_t substitute;
};

static hk_mutation_state_t write_memory(void *ctx, uintptr_t address,
                                        const uint8_t *data, size_t size) {
    (void)ctx;
    return hk_native_patch_memory((void *)address, data, size);
}

static hk_mutation_state_t write_pointer(void *ctx, uintptr_t address, uint64_t value) {
    (void)ctx;
    return hk_native_patch_pointer((void *)address, (void *)(uintptr_t)value);
}

static hk_engine_architecture_mask_t architecture(void) {
#if defined(__arm64e__)
    return HK_ENGINE_ARCHITECTURE_ARM64E;
#elif defined(__arm64__)
    return HK_ENGINE_ARCHITECTURE_ARM64;
#elif defined(__armv7s__) || defined(__ARM_ARCH_7S__)
    return HK_ENGINE_ARCHITECTURE_ARMV7S;
#else
    return HK_ENGINE_ARCHITECTURE_ARMV7;
#endif
}

static uint32_t ios_version(void) {
    char version[32] = {0};
    size_t size = sizeof(version) - 1;
    unsigned major = 0, minor = 0, patch = 0;
    if (sysctlbyname("kern.osproductversion", version, &size, NULL, 0) == 0 &&
        sscanf(version, "%u.%u.%u", &major, &minor, &patch) >= 1) {
        return HK_ENGINE_IOS_VERSION(major, minor, patch);
    }
    // Systems too old for that sysctl run at least the deployment target.
    return __IPHONE_OS_VERSION_MIN_REQUIRED;
}

static void add(hk_runtime_t *runtime, const hk_engine_vtable_t *engine,
                const void *ctx) {
    (void)hk_runtime_register_engine(runtime, engine, (void *)ctx);
}

static void add_provider(hk_runtime_t *runtime, hk_provider_engine_ctx_t *ctx,
                         const hk_provider_t *provider, hk_provider_calls_t calls) {
    *ctx = (hk_provider_engine_ctx_t){
        .provider = provider,
        .calls = calls,
        .catalog = runtime->catalog,
        .pages = hk_platform_pages,
    };
    add(runtime, &provider->engine, ctx);
}

static void add_arm64_engines(hk_runtime_t *runtime, struct hk_platform *platform) {
    platform->rebind = (hk_rebind_engine_ctx_t){
        .write = write_pointer, .catalog = runtime->catalog,
    };
    add(runtime, &hk_rebind_engine, &platform->rebind);

    platform->memory = (hk_memory_engine_ctx_t){
        .write = write_memory, .catalog = runtime->catalog,
    };
    add(runtime, &hk_memory_engine, &platform->memory);

#if defined(HK_ARM64_PROVIDERS)
    // Dobby is last of the providers: its relocator writes a page with execute
    // permission removed, so it faults any thread running code on that page.
    // Measured on device, Gum and ElleKit do not. HookKit's own engines stay
    // after the providers: routing picks an engine during analysis and does
    // not fall back, and theirs is the trampoline a target may not reach.
    add_provider(runtime, &platform->gum, &hk_provider_gum, hk_platform_gum);
    add_provider(runtime, &platform->ellekit, &hk_provider_ellekit, hk_platform_ellekit);
    add_provider(runtime, &platform->dobby, &hk_provider_dobby, hk_platform_dobby);
#endif

    platform->terminal = (hk_inline_engine_ctx_t){
        .write = write_memory, .catalog = runtime->catalog,
    };
    add(runtime, &hk_inline_engine, &platform->terminal);

    platform->relocating = (hk_reloc_engine_ctx_t){
        .pages = hk_platform_pages, .write = write_memory, .catalog = runtime->catalog,
    };
    add(runtime, &hk_reloc_inline_engine, &platform->relocating);

    // After the dynamic variant: routing picks one engine and does not fall
    // back, so the fixed pool must not take hooks that could use a new page.
    platform->relocating_static = platform->relocating;
    platform->relocating_static.pages = hk_platform_static_pages;
    add(runtime, &hk_static_inline_engine, &platform->relocating_static);

    platform->objc_entry = (hk_objc_entry_engine_ctx_t){
        .runtime = &hk_platform_objc, .reloc = &platform->relocating,
    };
    add(runtime, &hk_objc_entry_engine, &platform->objc_entry);
    platform->objc_entry_static = (hk_objc_entry_engine_ctx_t){
        .runtime = &hk_platform_objc, .reloc = &platform->relocating_static,
    };
    add(runtime, &hk_objc_entry_static_engine, &platform->objc_entry_static);
}

hk_status_t hk_platform_attach(hk_runtime_t *runtime) {
    struct hk_platform *platform = calloc(1, sizeof(*platform));
    if (!platform) {
        return HK_STATUS_OUT_OF_MEMORY;
    }
    runtime->platform = platform;
    runtime->platform_architecture = architecture();
    runtime->platform_ios_version = ios_version();

    add(runtime, &hk_objc_engine, &hk_platform_objc);
    if (hk_native_supported()) {
        add_arm64_engines(runtime, platform);
    }
    add_provider(runtime, &platform->substitute, &hk_provider_substitute,
                 hk_platform_substitute);
    return HK_STATUS_OK;
}

void hk_platform_detach(hk_runtime_t *runtime) {
    free(runtime->platform);
}
