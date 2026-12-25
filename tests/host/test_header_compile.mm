#import <Foundation/Foundation.h>
#include "header_compile_common.h"

static hk_status_t (*const g_copy_artifacts_fn)(const hk_report_t *, hk_artifact_snapshot_t **) = &hk_report_copy_artifacts;
static void (*const g_release_snapshot_fn)(hk_artifact_snapshot_t *) = &hk_artifact_snapshot_release;
static hk_status_t (*const g_find_symbol_fn)(hk_runtime_t *, const char *, const char *, void **) = &hk_runtime_find_symbol;

static hk_memory_target_t make_sample_memory_target() {
    hk_memory_target_t target;
    target.struct_size = sizeof(target);
    target.struct_version = HK_ABI_VERSION_3_0;
    target.address = 0x1000;
    target.address_is_image_relative = false;

    target.base_image.struct_size = sizeof(target.base_image);
    target.base_image.struct_version = HK_ABI_VERSION_3_0;
    target.base_image.kind = HK_IMAGE_ANY_LOADED;
    target.base_image.path = nullptr;
    target.base_image.header = nullptr;
    target.base_image.explicit_set = nullptr;
    target.base_image.explicit_set_count = 0;

    target.replacement_bytes.data = nullptr;
    target.replacement_bytes.size = 0;
    target.expected_bytes.data = nullptr;
    target.expected_bytes.size = 0;
    target.expected_mask.data = nullptr;
    target.expected_mask.size = 0;
    target.size = 0;
    target.kind = HK_MEMORY_KIND_CODE;
    return target;
}

int main() {
    exercise_swift_target();
    exercise_objc_wrapper();
    hk_memory_target_t target = make_sample_memory_target();
    SEL sel = (SEL)"hk_test_selector";

    (void)target;
    (void)sel;
    if (g_copy_artifacts_fn == nullptr || g_release_snapshot_fn == nullptr ||
        g_find_symbol_fn == nullptr) {
        return 1;
    }
    return 0;
}
