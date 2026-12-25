// The calls into each hooking library, for hk_provider_engine_ctx_t.

#ifndef HK_PLATFORM_PROVIDERS_H
#define HK_PLATFORM_PROVIDERS_H

#include "../engines/HKProviderEngine.h"

#if defined(HK_ARM64_PROVIDERS)
// Linked into the framework.
extern const hk_provider_calls_t hk_platform_dobby;
#endif
extern const hk_provider_calls_t hk_platform_gum;
extern const hk_provider_calls_t hk_platform_ellekit;
extern const hk_provider_calls_t hk_platform_substitute;

bool hk_platform_ellekit_installed(void);

#endif // HK_PLATFORM_PROVIDERS_H
