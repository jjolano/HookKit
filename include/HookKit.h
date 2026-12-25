#ifndef hookkit_h
#define hookkit_h

#import <Foundation/Foundation.h>
#import <HookKit/HookKitLegacyTypes.h>

// The Objective-C API of HookKit 2.x, as far as Shadow 3.7.6 uses it. New code
// should use <HookKit/HookKit.h>.
//
// HK_ERR_NOT_SUPPORTED means that nothing was written. After HK_ERR or
// HK_ERR_PARTIAL the target may have changed, so do not try it another way.
//
// Set the types and batching before hooking. Any thread may add hooks to a batch.
//
// Symbol names are given as to Substrate: C ones without the leading underscore,
// C++ ones with it.

@interface HKSubstitutor : NSObject

// The backend to use, as one of the bits from getAvailableSubstitutorTypes, or
// HK_LIB_NONE to have one chosen. The bits do not match the HK_LIB_ names: look
// them up with getSubstitutorTypeInfo:.
@property (assign, nonatomic) hookkit_lib_t types;

// While YES, hooks are only collected until executeHooks, and HK_OK means that one
// was accepted.
@property (assign, nonatomic) BOOL batching;

// Does nothing.
- (void)initLibraries;

+ (hookkit_lib_t)getAvailableSubstitutorTypes;

// The id, name, type and selectable of each of these backends.
+ (NSArray<NSDictionary *> *)getSubstitutorTypeInfo:(hookkit_lib_t)types;

+ (instancetype)defaultSubstitutor;

// A selector that only names a class method hooks that. *old_ptr is set to NULL
// when a valid request is refused.
- (hookkit_status_t)hookMessageInClass:(Class)objcClass withSelector:(SEL)selector withReplacement:(void *)replacement outOldPtr:(void **)old_ptr;

- (hookkit_status_t)hookFunction:(void *)function withReplacement:(void *)replacement outOldPtr:(void **)old_ptr;

// NULL if no image with that path is loaded. Close each image once.
- (HKImageRef)openImage:(NSString *)path;
- (void)closeImage:(HKImageRef)image;

// Searches every image when `image` is NULL.
- (void *)findSymbolInImage:(HKImageRef)image symbolName:(NSString *)symbolName;

// A single hook returns its own status. Of several, HK_ERR_PARTIAL if some were
// installed and HK_ERR if none.
// Call from one thread at a time.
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
