// HKSubstitutor compatibility surface: discovery, setTypes:/initLibraries,
// single and batched function hooks, and image/symbol lookup.
#import <Foundation/Foundation.h>
#import <HookKit.h>

#include <stdio.h>

__attribute__((noinline)) static int hk_legacy_abi_function(void) {
    return 5;
}

__attribute__((noinline)) static int hk_legacy_abi_replacement(void) {
    return 9;
}

__attribute__((noinline)) static int hk_legacy_batch_function_a(void) {
    return 31;
}

__attribute__((noinline)) static int hk_legacy_batch_replacement_a(void) {
    return 32;
}

__attribute__((noinline)) static int hk_legacy_batch_function_b(void) {
    return 41;
}

__attribute__((noinline)) static int hk_legacy_batch_replacement_b(void) {
    return 42;
}

int main(void) {
    @autoreleasepool {
        hookkit_lib_t available_types = [HKSubstitutor getAvailableSubstitutorTypes];
        NSArray *type_info = [HKSubstitutor getSubstitutorTypeInfo:available_types];
        if (!type_info) {
            puts("HookKit legacy ABI: FAIL introspection");
            return 1;
        }

        HKSubstitutor *substitutor = [HKSubstitutor defaultSubstitutor];
        if (!substitutor) {
            puts("HookKit legacy ABI: FAIL default");
            return 1;
        }
        // v1 type bits are opaque enumeration tokens; leave this ABI probe on
        // the automatic route for its mixed function/image exercise.
        [substitutor setTypes:HK_LIB_NONE];
        [substitutor initLibraries];

        if ([substitutor openImage:@"/definitely/not/a/loaded/image"] != NULL) {
            puts("HookKit legacy ABI: FAIL unknown image");
            return 1;
        }
        HKImageRef image = [substitutor openImage:@"/usr/lib/libobjc.A.dylib"];
        if (image) {
            if (![substitutor findSymbolInImage:image symbolName:@"objc_msgSend"]) {
                puts("HookKit legacy ABI: FAIL image symbol");
                return 1;
            }
            [substitutor closeImage:image];
        }
        if (![substitutor findSymbolInImage:NULL symbolName:@"objc_msgSend"]) {
            puts("HookKit legacy ABI: FAIL global symbol");
            return 1;
        }

        void *old_function = NULL;
        if ([substitutor hookFunction:(void *)hk_legacy_abi_function
                       withReplacement:(void *)hk_legacy_abi_replacement
                             outOldPtr:&old_function] != HK_OK ||
            !old_function || hk_legacy_abi_function() != 9) {
            puts("HookKit legacy ABI: FAIL function");
            return 1;
        }

        HKSubstitutor *batched = [HKSubstitutor new];
        [batched setBatching:YES];
        void *batch_old_a = NULL;
        void *batch_old_b = NULL;
        if ([batched hookFunction:(void *)hk_legacy_batch_function_a
                   withReplacement:(void *)hk_legacy_batch_replacement_a
                          outOldPtr:&batch_old_a] != HK_OK ||
            [batched hookFunction:(void *)hk_legacy_batch_function_b
                   withReplacement:(void *)hk_legacy_batch_replacement_b
                          outOldPtr:&batch_old_b] != HK_OK ||
            batch_old_a || batch_old_b ||
            hk_legacy_batch_function_a() != 31 ||
            hk_legacy_batch_function_b() != 41 ||
            [batched executeHooks] != HK_OK ||
            !batch_old_a || !batch_old_b ||
            hk_legacy_batch_function_a() != 32 ||
            hk_legacy_batch_function_b() != 42) {
            puts("HookKit legacy ABI: FAIL batching");
            return 1;
        }

        puts("HookKit legacy ABI: PASS");
        return 0;
    }
}
