#ifndef hookkit_h
#define hookkit_h

#import <Foundation/Foundation.h>
#import <HookKit/HookKitLegacyTypes.h>

/*
 * HookKit Objective-C compatibility surface.
 *
 * This is exactly the contract Shadow 3.7.6 consumes: HKSubstitutor
 * discovery/selection, batched and immediate message/function hooks, and
 * image/symbol lookup. Current Shadow uses the C 3.0 API
 * (<HookKit/HookKit.h>) instead.
 *
 * Retired, not part of this contract: the v1 module classes, Modulous plugin
 * loading, category/strategy routing, memory and Swift hook selectors, and
 * the old provider-call shim.
 *
 * Type tokens: getAvailableSubstitutorTypes returns one opaque bit per
 * discoverable current engine. The bit values are enumeration tokens, not
 * meanings of the HK_LIB_* names; obtain the matching id/name/type row from
 * getSubstitutorTypeInfo:. HK_LIB_NONE leaves automatic routing.
 *
 * Threading: configure types and batching before hooking. Enqueueing is
 * thread-safe; executeHooks must be called from one thread at a time.
 *
 * HK_ERR_NOT_SUPPORTED means the target was not installed and nothing was
 * written; old_ptr is cleared on a clean refusal. HK_ERR_PARTIAL and HK_ERR
 * from a mutating call are terminal: the target may have changed.
 *
 * Symbol names are Substrate-style: C symbols carry no leading underscore
 * ("malloc"); C++ mangled names keep their leading underscore.
 */

@interface HKSubstitutor : NSObject

// Exact per-instance backend selection from a getAvailableSubstitutorTypes
// bit (setTypes:). HK_LIB_NONE leaves automatic routing.
@property (assign, nonatomic) hookkit_lib_t types;

// Queue-always batching: while YES every hook call is queued and returns
// HK_OK meaning accepted, not installed. executeHooks drains the queue.
@property (assign, nonatomic) BOOL batching;

// Compatibility no-op; selection happens at setTypes:.
- (void)initLibraries;

// One opaque bit per discoverable current engine. Discovery does not
// activate a backend.
+ (hookkit_lib_t)getAvailableSubstitutorTypes;

// Returns id/name/type/selectable rows, filtered by `types`.
+ (NSArray<NSDictionary *> *)getSubstitutorTypeInfo:(hookkit_lib_t)types;

// Process-wide automatic substitutor.
+ (instancetype)defaultSubstitutor;

// Facade-native Objective-C runtime hook. Class-method-only selectors are
// dispatched through the metaclass. Without batching the return value is
// final; with batching HK_OK means queued.
- (hookkit_status_t)hookMessageInClass:(Class)objcClass withSelector:(SEL)selector withReplacement:(void *)replacement outOldPtr:(void **)old_ptr;

// C function hook by address. Same batching rule.
- (hookkit_status_t)hookFunction:(void *)function withReplacement:(void *)replacement outOldPtr:(void **)old_ptr;

// Owned image handle, or NULL when the path is not a loaded image. Handles
// are single-threaded and must be closed exactly once.
- (HKImageRef)openImage:(NSString *)path;
- (void)closeImage:(HKImageRef)image;

// image == NULL searches all loaded images. Returns NULL when the symbol is
// not found.
- (void *)findSymbolInImage:(HKImageRef)image symbolName:(NSString *)symbolName;

// Installs every queued hook. Returns HK_OK if all succeeded, HK_ERR_PARTIAL
// if some did, HK_ERR if all failed; old_ptr cells are published only for
// successful or early-published operations. Call from one thread at a time.
- (hookkit_status_t)executeHooks;

@end

#ifndef HK_SUBSTITUTOR
#define HK_SUBSTITUTOR [HKSubstitutor defaultSubstitutor]
#endif

#define HKEnableBatching()  [HK_SUBSTITUTOR setBatching:YES]
#define HKDisableBatching() [HK_SUBSTITUTOR setBatching:NO]
#define HKExecuteBatch()    [HK_SUBSTITUTOR executeHooks]

#define HKHookMessage(_class, _sel, _imp, _result)  [HK_SUBSTITUTOR hookMessageInClass:_class withSelector:_sel withReplacement:_imp outOldPtr:(void **)_result]

#define HKOpenImage(_path)          (void *)[HK_SUBSTITUTOR openImage:@(_path)]
#define HKCloseImage(_image)        [HK_SUBSTITUTOR closeImage:(HKImageRef)_image]
#define HKFindSymbol(_image, _sym)  [HK_SUBSTITUTOR findSymbolInImage:(HKImageRef)_image symbolName:@(_sym)]

#endif
