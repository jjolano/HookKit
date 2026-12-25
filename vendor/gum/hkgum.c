// The dylib through which HookKit uses Frida Gum. Kept out of the framework, which
// loads it at run time, so that this is the only code derived from Gum.
//
// See gum.lock for its version, and packaging/layout/usr/share/doc/hookkit for its
// licence.
#include "frida-gum.h"

__attribute__((constructor)) static void hkgum_ctor(void) { gum_init_embedded(); }

// Returns a GumReplaceReturn, 0 for success. The transaction functions cannot fail.
int hkgum_hook_function(void *address, void *replacement, void **out_original) {
    return gum_interceptor_replace(gum_interceptor_obtain(), address, replacement, out_original, NULL);
}
void hkgum_begin_transaction(void) { gum_interceptor_begin_transaction(gum_interceptor_obtain()); }
void hkgum_end_transaction(void)   { gum_interceptor_end_transaction(gum_interceptor_obtain()); }
