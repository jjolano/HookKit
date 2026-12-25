#import <Foundation/Foundation.h>
#include "header_compile_common.h"

static hk_image_identity_t make_sample_image_identity(void) {
    hk_image_identity_t image;
    image.struct_size = sizeof(image);
    image.struct_version = HK_ABI_VERSION_3_0;
    image.path = "/usr/lib/libsystem_kernel.dylib";
    image.uuid_present = true;
    memset(image.uuid, 0xAB, sizeof(image.uuid));
    image.slide = 0;
    return image;
}

static hk_objc_target_t make_sample_objc_target(void) {
    hk_objc_target_t target;
    target.struct_size = sizeof(target);
    target.struct_version = HK_ABI_VERSION_3_0;

    // @selector() and message sends would need the GNU ObjC runtime.
    Class cls = (Class)0;
    SEL sel = (SEL)"hk_test_selector";

    target.cls = (void *)cls;
    target.class_name = NULL;
    target.sel = (void *)sel;
    target.selector_name = NULL;
    target.method_kind = HK_OBJC_INSTANCE_METHOD;
    target.inheritance_policy = HK_OBJC_LOCAL_METHOD_ONLY;
    target.availability = HK_AVAILABILITY_REQUIRED_NOW;
    return target;
}

int main(void) {
    exercise_swift_target();
    exercise_objc_wrapper();
    hk_objc_target_t target = make_sample_objc_target();
    hk_image_identity_t image = make_sample_image_identity();
    (void)target;
    (void)image;
    return 0;
}
