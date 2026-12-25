#ifndef HK_DEVICE_TEST_SUPPORT_H
#define HK_DEVICE_TEST_SUPPORT_H

#include <stdio.h>
#include <HookKit/HookKitResolver.h>

static inline bool device_test_address_spec(hk_hook_spec_t *spec, const char *id,
                                            void *target, void *replacement) {
    if (!hk_resolved_entry_spec_init(spec, id, target, replacement)) return false;
    spec->target.address.may_strip_pac_or_thumb_state = false;
    spec->preferred_reach = 0;
    return true;
}

static inline int device_test_fail(const char *label, const char *message) {
    fprintf(stderr, "%s: FAIL: %s\n", label, message);
    return 1;
}

static inline int device_test_fail_provider(const char *label, const char *provider,
                                            const char *message) {
    fprintf(stderr, "%s %s: FAIL: %s\n", label, provider, message);
    return 1;
}

#endif
