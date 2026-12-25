// The Objective-C interface HookKit 2.x consumers link against, on top of 3.0.

#import "../../include/HookKit.h"
#import "HKLegacyFacade.h"

#include "../core/HKCompat.h"

#import <objc/runtime.h>

#include <stdlib.h>
#include <string.h>

enum { HK_LEGACY_IMAGE_MAGIC = 0x484B3349u };

struct HKImage {
    uint32_t magic;
    char *path;
};

static bool collect_backend_id(void *opaque, hk_string_view_t backend_id,
                               hk_string_view_t display_name) {
    (void)display_name;
    [(__bridge NSMutableArray *)opaque addObject:
        [[NSString alloc] initWithBytes:backend_id.data
                                 length:backend_id.length
                               encoding:NSUTF8StringEncoding]];
    return true;
}

// A backend's legacy type is the bit at its index here.
static NSArray<NSString *> *available_backend_ids(void) {
    NSMutableArray<NSString *> *ids = [NSMutableArray array];
    (void)hk_runtime_enumerate_backends(hk_shared_runtime(), collect_backend_id,
                                        (__bridge void *)ids);
    return ids;
}

static hookkit_lib_t type_at_index(NSUInteger index) {
    return (hookkit_lib_t)(1u << index);
}

// NULL selects automatically. A type that names no present backend selects none,
// rather than falling back to automatic.
static NSString *backend_id_for_types(hookkit_lib_t types) {
    if (types == HK_LIB_NONE) {
        return nil;
    }
    NSArray<NSString *> *available = available_backend_ids();
    for (NSUInteger i = 0; i < available.count; i++) {
        if ((types & type_at_index(i)) != 0) {
            return available[i];
        }
    }
    return @"";
}

@implementation HKSubstitutor {
    hookkit_lib_t _types;
    NSString *_backendID;
    BOOL _batching;
    NSMutableData *_queuedOperations;  // of hk_legacy_operation_t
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
    hookkit_lib_t types = HK_LIB_NONE;
    const NSUInteger count = available_backend_ids().count;
    for (NSUInteger i = 0; i < count; i++) {
        types = (hookkit_lib_t)(types | type_at_index(i));
    }
    return types;
}

+ (NSArray<NSDictionary *> *)getSubstitutorTypeInfo:(hookkit_lib_t)types {
    NSArray<NSString *> *available = available_backend_ids();
    NSMutableArray<NSDictionary *> *info = [NSMutableArray array];
    for (NSUInteger i = 0; i < available.count; i++) {
        if ((types & type_at_index(i)) != 0) {
            [info addObject:@{
                @"id": available[i],
                @"name": available[i],
                @"type": @(type_at_index(i)),
                @"selectable": @YES,
            }];
        }
    }
    return [info copy];
}

- (instancetype)init {
    self = [super init];
    if (self) {
        _queuedOperations = [NSMutableData new];
    }
    return self;
}

- (hookkit_lib_t)types { return _types; }
- (void)setTypes:(hookkit_lib_t)types {
    _types = types;
    // Resolved now: another backend appearing later would shift the bits.
    _backendID = backend_id_for_types(types);
}
- (BOOL)batching { return _batching; }
- (void)setBatching:(BOOL)batching { _batching = batching; }

- (void)initLibraries {
    // setTypes: already did the work. 2.x callers still send this.
}

- (hookkit_status_t)applyOrQueue:(hk_legacy_operation_t)operation {
    if (!operation.target || !operation.replacement) {
        return HK_ERR_INVALID_ARGUMENT;
    }
    if (!_batching) {
        return hk_legacy_apply(&operation, 1, _backendID.UTF8String);
    }
    @synchronized(self) {
        [_queuedOperations appendBytes:&operation length:sizeof(operation)];
    }
    return HK_OK;
}

- (hookkit_status_t)hookMessageInClass:(Class)objcClass
                         withSelector:(SEL)selector
                      withReplacement:(void *)replacement
                             outOldPtr:(void **)oldPtr {
    if (!selector) {
        return HK_ERR_INVALID_ARGUMENT;
    }
    Class dispatchClass = class_getInstanceMethod(objcClass, selector)
        ? objcClass : object_getClass(objcClass);
    return [self applyOrQueue:(hk_legacy_operation_t){
        .target = (__bridge void *)dispatchClass,
        .selector = (void *)selector,
        .replacement = replacement,
        .out_original = oldPtr,
    }];
}

- (hookkit_status_t)hookFunction:(void *)function
                  withReplacement:(void *)replacement
                         outOldPtr:(void **)oldPtr {
    return [self applyOrQueue:(hk_legacy_operation_t){
        .target = function,
        .replacement = replacement,
        .out_original = oldPtr,
    }];
}

- (HKImageRef)openImage:(NSString *)path {
    if (![path isKindOfClass:[NSString class]] || path.length == 0) {
        return NULL;
    }
    const hk_image_selector_t selector = {
        .struct_size = sizeof(selector),
        .struct_version = HK_ABI_VERSION_3_0,
        .kind = HK_IMAGE_EXACT_PATH,
        .path = path.fileSystemRepresentation,
    };
    hk_runtime_t *runtime = hk_shared_runtime();
    if (!runtime || !hk_runtime_image_loaded(runtime, &selector)) {
        return NULL;
    }
    struct HKImage *image = calloc(1, sizeof(*image));
    char *copy = strdup(selector.path);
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
    const struct HKImage *image = (const struct HKImage *)opaqueImage;
    if (![symbolName isKindOfClass:[NSString class]] ||
        (image && image->magic != HK_LEGACY_IMAGE_MAGIC)) {
        return NULL;
    }
    void *address = NULL;
    (void)hk_runtime_find_symbol(hk_shared_runtime(), image ? image->path : NULL,
                                 symbolName.UTF8String, &address);
    return address;
}

- (hookkit_status_t)executeHooks {
    NSMutableData *operations;
    @synchronized(self) {
        operations = _queuedOperations;
        _queuedOperations = [NSMutableData new];
    }
    return hk_legacy_apply(operations.mutableBytes,
                           operations.length / sizeof(hk_legacy_operation_t),
                           _backendID.UTF8String);
}

@end
