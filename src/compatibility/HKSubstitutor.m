// HookKit Objective-C compatibility facade: the Shadow 3.7.6 HKSubstitutor
// contract translated into HookKit 3 plans/engines.

#import "../../include/HookKit.h"
#import "HKLegacyFacade.h"

#include "../core/HKRuntimeInternal.h"

#import <objc/runtime.h>

#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

enum { HK_LEGACY_IMAGE_MAGIC = 0x484B3349u };

struct HKImage {
    uint32_t magic;
    char *path;
};

@interface HKLegacyOperation : NSObject {
@public
    void *oldPtr;
    // id_buf holds the unique stable_hook_id and must outlive
    // hk_plan_add_hook's deep copy.
    hk_hook_spec_t spec;
    char id_buf[48];
}
@end

@implementation HKLegacyOperation
@end

static bool hk_legacy_collect_backend_id(void *opaque,
                                         hk_string_view_t backend_id,
                                         hk_string_view_t display_name) {
    (void)display_name;
    NSMutableArray<NSString *> *ids = (__bridge NSMutableArray *)opaque;
    NSString *identifier = [[NSString alloc] initWithBytes:backend_id.data
                                                     length:backend_id.length
                                                   encoding:NSUTF8StringEncoding];
    if (identifier) {
        [ids addObject:identifier];
    }
    return true;
}

static NSArray<NSString *> *hk_legacy_available_backend_ids(void) {
    hk_runtime_t *runtime = hk_shared_runtime();
    if (!runtime) {
        return @[];
    }
    NSMutableArray<NSString *> *ids = [NSMutableArray new];
    (void)hk_runtime_enumerate_backends(runtime,
                                        hk_legacy_collect_backend_id,
                                        (__bridge void *)ids);
    return [ids copy];
}

static hookkit_lib_t hk_legacy_type_for_backend_index(NSUInteger index) {
    // hookkit_lib_t is a signed legacy bitmask, so leave its sign bit unused.
    if (index >= (sizeof(hookkit_lib_t) * CHAR_BIT) - 1) {
        return HK_LIB_NONE;
    }
    return (hookkit_lib_t)(UINTMAX_C(1) << index);
}

static NSString *hk_legacy_backend_id_for_types(hookkit_lib_t types) {
    if (types == HK_LIB_NONE) {
        return nil;
    }
    NSArray<NSString *> *available = hk_legacy_available_backend_ids();
    for (NSUInteger i = 0; i < available.count; i++) {
        hookkit_lib_t type = hk_legacy_type_for_backend_index(i);
        if (type == HK_LIB_NONE) {
            break;
        }
        id candidate = [available objectAtIndex:i];
        if (![candidate isKindOfClass:[NSString class]]) {
            continue;
        }
        if ((types & type) != 0) {
            return (NSString *)candidate;
        }
    }
    // A non-NONE type that matches no current engine keeps the strict
    // selection empty (no route), not automatic.
    return @"";
}

@implementation HKSubstitutor {
    hookkit_lib_t _types;
    NSString *_backendIDCSV;
    BOOL _batching;
    NSMutableArray<HKLegacyOperation *> *_queuedOperations;
}

+ (instancetype)defaultSubstitutor {
    static HKSubstitutor *substitutor;
    @synchronized(self) {
        if (!substitutor) {
            substitutor = [self new];
        }
    }
    return substitutor;
}

+ (hookkit_lib_t)getAvailableSubstitutorTypes {
    NSArray<NSString *> *backend_ids = hk_legacy_available_backend_ids();
    hookkit_lib_t types = HK_LIB_NONE;
    for (NSUInteger i = 0; i < backend_ids.count; i++) {
        hookkit_lib_t type = hk_legacy_type_for_backend_index(i);
        if (type == HK_LIB_NONE) {
            break;
        }
        id candidate = [backend_ids objectAtIndex:i];
        if ([candidate isKindOfClass:[NSString class]]) {
            types = (hookkit_lib_t)(types | type);
        }
    }
    return types;
}

+ (NSArray<NSDictionary *> *)getSubstitutorTypeInfo:(hookkit_lib_t)types {
    if (types == HK_LIB_NONE) {
        return @[];
    }
    NSArray<NSString *> *backend_ids = hk_legacy_available_backend_ids();
    NSMutableArray<NSDictionary *> *info = [NSMutableArray array];
    for (NSUInteger i = 0; i < backend_ids.count; i++) {
        hookkit_lib_t type = hk_legacy_type_for_backend_index(i);
        if (type == HK_LIB_NONE) {
            break;
        }
        id candidate = [backend_ids objectAtIndex:i];
        if (![candidate isKindOfClass:[NSString class]]) {
            continue;
        }
        if ((types & type) == 0) {
            continue;
        }
        NSString *identifier = (NSString *)candidate;
        if (identifier.length > 0) {
            [info addObject:@{
                @"id": identifier,
                @"name": identifier,
                @"type": @(type),
                @"selectable": @YES,
            }];
        }
    }
    return [info copy];
}

- (instancetype)init {
    self = [super init];
    if (self) {
        _queuedOperations = [NSMutableArray new];
    }
    return self;
}

- (hookkit_lib_t)types { return _types; }
- (void)setTypes:(hookkit_lib_t)types {
    _types = types;
    _backendIDCSV = hk_legacy_backend_id_for_types(types);
}
- (BOOL)batching { return _batching; }
- (void)setBatching:(BOOL)batching { _batching = batching; }

- (void)initLibraries {
    // v1 resolved the ID/type pair at setTypes:. Recomputing an opaque type
    // later could bind a newly discovered engine at a different index.
}

- (hookkit_status_t)hookMessageInClass:(Class)objcClass
                         withSelector:(SEL)selector
                      withReplacement:(void *)replacement
                             outOldPtr:(void **)oldPtr {
    if (!objcClass || !selector || !replacement) {
        return HK_ERR_INVALID_ARGUMENT;
    }
    Class dispatchClass = class_getInstanceMethod(objcClass, selector)
        ? objcClass : object_getClass(objcClass);
    if (_batching) {
        HKLegacyOperation *operation = [HKLegacyOperation new];
        operation->oldPtr = oldPtr;
        hookkit_status_t build = hk_legacy_build_objc_spec(
            (__bridge void *)dispatchClass, (void *)selector, replacement,
            oldPtr, operation->id_buf, sizeof(operation->id_buf),
            &operation->spec);
        if (build != HK_OK) {
            return build;
        }
        @synchronized(self) { [_queuedOperations addObject:operation]; }
        return HK_OK;
    }
    return hk_legacy_hook_objc((__bridge void *)dispatchClass, (void *)selector,
                               replacement, oldPtr, _backendIDCSV.UTF8String);
}

- (hookkit_status_t)hookFunction:(void *)function
                  withReplacement:(void *)replacement
                         outOldPtr:(void **)oldPtr {
    if (!function || !replacement) {
        return HK_ERR_INVALID_ARGUMENT;
    }
    if (_batching) {
        HKLegacyOperation *operation = [HKLegacyOperation new];
        operation->oldPtr = oldPtr;
        hookkit_status_t build = hk_legacy_build_function_spec(
            function, replacement, oldPtr,
            operation->id_buf, sizeof(operation->id_buf), &operation->spec);
        if (build != HK_OK) {
            return build;
        }
        @synchronized(self) { [_queuedOperations addObject:operation]; }
        return HK_OK;
    }
    return hk_legacy_hook_function(function, replacement, oldPtr,
                                   _backendIDCSV.UTF8String);
}

- (HKImageRef)openImage:(NSString *)path {
    if (![path isKindOfClass:[NSString class]] || path.length == 0) {
        return NULL;
    }
    hk_runtime_t *runtime = hk_shared_runtime();
    if (!runtime) {
        return NULL;
    }
    hk_image_selector_t selector;
    memset(&selector, 0, sizeof(selector));
    selector.struct_size = sizeof(selector);
    selector.struct_version = HK_ABI_VERSION_3_0;
    selector.kind = HK_IMAGE_EXACT_PATH;
    selector.path = path.fileSystemRepresentation;
    if (!hk_runtime_image_loaded(runtime, &selector)) {
        return NULL;
    }
    struct HKImage *image = calloc(1, sizeof(*image));
    char *copy = strdup(path.fileSystemRepresentation);
    if (!image || !copy) {
        free(image);
        free(copy);
        return NULL;
    }
    image->magic = HK_LEGACY_IMAGE_MAGIC;
    image->path = copy;
    return image;
}

- (void)closeImage:(HKImageRef)opaqueImage {
    struct HKImage *image = (struct HKImage *)opaqueImage;
    if (!image || image->magic != HK_LEGACY_IMAGE_MAGIC) {
        return;
    }
    image->magic = 0;
    free(image->path);
    free(image);
}

- (void *)findSymbolInImage:(HKImageRef)opaqueImage
                 symbolName:(NSString *)symbolName {
    if (![symbolName isKindOfClass:[NSString class]] || symbolName.length == 0) {
        return NULL;
    }
    const struct HKImage *image = (const struct HKImage *)opaqueImage;
    const char *path = NULL;
    if (image) {
        if (image->magic != HK_LEGACY_IMAGE_MAGIC) {
            return NULL;
        }
        path = image->path;
    }
    hk_runtime_t *runtime = hk_shared_runtime();
    if (!runtime) {
        return NULL;
    }
    void *address = NULL;
    (void)hk_runtime_find_symbol(runtime, path, symbolName.UTF8String,
                                 &address);
    return address;
}

- (hookkit_status_t)executeHooks {
    NSArray<HKLegacyOperation *> *operations;
    @synchronized(self) {
        operations = [_queuedOperations copy];
        [_queuedOperations removeAllObjects];
    }
    size_t count = operations.count;
    if (count == 0) {
        return HK_OK;
    }

    hk_hook_spec_t *specs = malloc(count * sizeof(*specs));
    void ***originals = malloc(count * sizeof(*originals));
    hookkit_status_t *results = malloc(count * sizeof(*results));
    if (specs && originals && results) {
        for (size_t i = 0; i < count; i++) {
            HKLegacyOperation *operation = [operations objectAtIndex:i];
            specs[i] = operation->spec;
            originals[i] = operation->oldPtr;
        }
        hookkit_status_t status = hk_legacy_apply_specs(
            specs, originals, count, results, _backendIDCSV.UTF8String);
        free(specs);
        free(originals);
        free(results);
        return status;
    }
    free(specs);
    free(originals);
    free(results);

    // Allocation failure: fall back to per-op plans rather than silently
    // dropping queued hooks.
    size_t succeeded = 0;
    for (HKLegacyOperation *operation in operations) {
        hookkit_status_t one_result = HK_ERR;
        void **one[1] = { operation->oldPtr };
        hookkit_status_t status = hk_legacy_apply_specs(
            &operation->spec, one, 1, &one_result, _backendIDCSV.UTF8String);
        succeeded += status == HK_OK;
    }
    if (succeeded == count) {
        return HK_OK;
    }
    return succeeded ? HK_ERR_PARTIAL : HK_ERR;
}

@end
