// Shadow 3.7.6's HookKit profile: discovery, setTypes:/initLibraries,
// batching, message/function hooks, and image/symbol lookup. This models its
// facade calls; it does not execute Shadow.
#import <Foundation/Foundation.h>
#import <HookKit.h>
#import <objc/message.h>
#import <objc/runtime.h>

#include <stdio.h>

static int shadow376_message_original(id self, SEL selector) {
    (void)self;
    (void)selector;
    return 7;
}

static int shadow376_message_replacement(id self, SEL selector) {
    (void)self;
    (void)selector;
    return 42;
}

__attribute__((noinline)) static int shadow376_function_original(void) {
    return 11;
}

__attribute__((noinline)) static int shadow376_function_replacement(void) {
    return 99;
}

static int fail(const char *message) {
    fprintf(stderr, "Shadow 3.7.6 profile: FAIL: %s\n", message);
    return 1;
}

int main(void) {
    @autoreleasepool {
        hookkit_lib_t available = [HKSubstitutor getAvailableSubstitutorTypes];
        NSArray<NSDictionary *> *info =
            [HKSubstitutor getSubstitutorTypeInfo:available];
        if (!info) {
            return fail("legacy provider discovery");
        }
        hookkit_lib_t seen_types = HK_LIB_NONE;
        for (NSUInteger i = 0; i < info.count; i++) {
            NSDictionary *backend = info[i];
            NSString *identifier = backend[@"id"];
            NSString *name = backend[@"name"];
            NSNumber *type = backend[@"type"];
            hookkit_lib_t expected_type = (hookkit_lib_t)(1u << i);
            hookkit_lib_t actual_type =
                (hookkit_lib_t)type.unsignedIntegerValue;
            if (![identifier isKindOfClass:[NSString class]] ||
                identifier.length == 0 ||
                ![name isKindOfClass:[NSString class]] ||
                name.length == 0 ||
                ![type isKindOfClass:[NSNumber class]] ||
                ![name isEqualToString:identifier] ||
                actual_type != expected_type ||
                (available & actual_type) == 0 ||
                (seen_types & actual_type) != 0) {
                return fail("legacy provider metadata");
            }
            seen_types = (hookkit_lib_t)(seen_types | actual_type);
        }
        if (available != seen_types) {
            return fail("legacy type enumeration");
        }

        HKSubstitutor *hooks = [HKSubstitutor defaultSubstitutor];
        if (!hooks) {
            return fail("default substitutor");
        }
        if (info.count > 0) {
            // Shadow resolves the user's library preference to one of these
            // opaque type bits, then calls setTypes: and initLibraries.
            hookkit_lib_t selected_type =
                (hookkit_lib_t)[info.firstObject[@"type"] unsignedIntegerValue];
            [hooks setTypes:selected_type];
            [hooks initLibraries];
        }
        // The functional probe below needs the automatic route because this
        // test intentionally enumerates every engine.
        [hooks setTypes:HK_LIB_NONE];

        Class super_class = objc_getClass("NSObject");
        SEL selector = sel_registerName("shadow376_value");
        Class profile_class = objc_allocateClassPair(super_class,
                                                      "HKShadow376ProfileObject", 0);
        if (!super_class || !selector || !profile_class ||
            !class_addMethod(profile_class, selector, (IMP)shadow376_message_original,
                             "i@:")) {
            return fail("class setup");
        }
        objc_registerClassPair(profile_class);
        id object = class_createInstance(profile_class, 0);
        int (*send_value)(id, SEL) = (int (*)(id, SEL))objc_msgSend;
        if (!object || send_value(object, selector) != 7) {
            return fail("message baseline");
        }

        HKEnableBatching();
        void *old_message = NULL;
        void *old_function = NULL;
        if (HKHookMessage(profile_class, selector,
                          (void *)shadow376_message_replacement, &old_message) != HK_OK ||
            [hooks hookFunction:(void *)shadow376_function_original
                withReplacement:(void *)shadow376_function_replacement
                       outOldPtr:&old_function] != HK_OK ||
            send_value(object, selector) != 7 || shadow376_function_original() != 11) {
            return fail("batched hook queue");
        }

        void *image = HKOpenImage("/usr/lib/system/libdyld.dylib");
        if (!image || !HKFindSymbol(image, "dlopen")) {
            return fail("image and symbol lookup");
        }
        HKCloseImage(image);

        if (HKExecuteBatch() != HK_OK ||
            old_message != (void *)shadow376_message_original ||
            !old_function || send_value(object, selector) != 42 ||
            ((int (*)(id, SEL))old_message)(object, selector) != 7 ||
            shadow376_function_original() != 99 ||
            ((int (*)(void))old_function)() != 11) {
            return fail("batched hook execution");
        }
        HKDisableBatching();

        puts("Shadow 3.7.6 profile: PASS");
        return 0;
    }
}
