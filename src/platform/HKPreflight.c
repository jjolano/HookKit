#include "HKPreflight.h"

#include <errno.h>
#include <pthread.h>

#include "../internal/HKPointerAuth.h"
#include "../native/hk_arm64.h"
#include "../native/hk_native.h"

static bool is_readable_code(uintptr_t address, size_t size) {
    return hk_native_range_readable((const void *)address, size) &&
           hk_native_range_executable((const void *)address, size);
}

static int check_window(uintptr_t target, uintptr_t replacement, size_t window) {
    if ((target & 3u) != 0 || (replacement & 3u) != 0 || target == replacement) {
        return EINVAL;
    }
    return is_readable_code(replacement, 4) && is_readable_code(target, window)
        ? 0 : EFAULT;
}

int hk_preflight_entry(uintptr_t target, uintptr_t replacement) {
    return check_window(hk_pac_strip_code(target), hk_pac_strip_code(replacement), 4);
}

int hk_preflight_fixed_window(uintptr_t target, uintptr_t replacement, size_t window) {
    if (!pthread_main_np()) {
        return EPERM;
    }
    target = hk_pac_strip_code(target);
    const int error = check_window(target, hk_pac_strip_code(replacement), window);
    if (error != 0) {
        return error;
    }
    return hk_arm64_has_patch_terminator((const void *)target, window) ||
                   hk_arm64_has_literal((const void *)target, window)
               ? EOPNOTSUPP : 0;
}
