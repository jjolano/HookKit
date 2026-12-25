// Replaces an entry in a Swift class's vtable, which is how non-final methods
// are called from Swift. The metadata is read directly, since no runtime
// function offers this.
//
// Layout and flags are those of the stable ABI for 64-bit classes with
// Objective-C interop, checked against swift-5.9.2-RELEASE: Metadata.h and
// MetadataValues.h in include/swift/ABI, and initClassVTable in
// stdlib/public/runtime/Metadata.cpp.

#ifndef hk_swift_h
#define hk_swift_h

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../../include/HookKit/HookKitSwift.h"
#include "hk_native.h"

// Plain C includes this too.
#if !defined(__OBJC__) && !defined(Class)
typedef struct objc_class *Class;
#endif

// TargetClassMetadata. Bit 1 of `Data` marks a Swift class; bit 0 did before the
// ABI was stable. `Description` is signed with the DA key, and null for classes
// made at run time such as KVO's.
#define HK_SWIFT_METADATA_DATA_OFFSET        0x20
#define HK_SWIFT_METADATA_IS_SWIFT_BIT       0x2
#define HK_SWIFT_METADATA_DESCRIPTION_OFFSET 0x40

// TargetClassDescriptor. The vtable header and method descriptors only sit at
// these offsets for a class that is not generic, has no resilient superclass
// and no special metadata initialization (bits 16-17).
#define HK_SWIFT_DESC_KIND_MASK          0x1F
#define HK_SWIFT_DESC_KIND_CLASS         16
#define HK_SWIFT_DESC_IS_GENERIC         0x80
#define HK_SWIFT_DESC_METADATA_INIT_MASK (3u << 16)
#define HK_SWIFT_DESC_CLASS_HAS_RESILIENT_SUPERCLASS (1u << 29)
#define HK_SWIFT_DESC_CLASS_HAS_VTABLE   (1u << 31)
#define HK_SWIFT_DESC_VTABLE_OFFSET      0x2C  // in words from the class pointer
#define HK_SWIFT_DESC_VTABLE_SIZE        0x30
#define HK_SWIFT_DESC_METHODS            0x34

// TargetMethodDescriptor: flags, then the implementation as a self-relative
// int32. A slot is signed with the IA key and its address blended with the
// discriminator in bits 16-31.
#define HK_SWIFT_METHOD_DESC_SIZE   8
#define HK_SWIFT_METHOD_IMPL_OFFSET 4
#define HK_SWIFT_METHOD_KIND_MASK   0x0F  // 0 for an ordinary method
#define HK_SWIFT_METHOD_IS_INSTANCE 0x10
#define HK_SWIFT_METHOD_IS_ASYNC    0x40
#define HK_SWIFT_METHOD_EXTRA_SHIFT 16

// Returned to callers by hk_swift_last_error_code.
#define HK_SWIFT_ERR_UNSUPPORTED          (-1)   // no swift_demangle in the process
#define HK_SWIFT_ERR_NOT_SWIFT            (-2)
#define HK_SWIFT_ERR_NOT_CLASS_DESCRIPTOR (-3)
#define HK_SWIFT_ERR_NO_VTABLE            (-4)
#define HK_SWIFT_ERR_UNSUPPORTED_LAYOUT   (-5)
#define HK_SWIFT_ERR_NOT_FOUND            (-6)
#define HK_SWIFT_ERR_AMBIGUOUS            (-7)
#define HK_SWIFT_ERR_PAC_MISMATCH         (-8)
#define HK_SWIFT_ERR_INVALID_INDEX        (-9)
#define HK_SWIFT_ERR_ARG                  (-10)
#define HK_SWIFT_ERR_WRITE                (-11)
#define HK_SWIFT_ERR_UNREADABLE           (-12)
#define HK_SWIFT_ERR_STALE                (-13)

// Of the last failed call in the process, not the thread.
HK_INTERNAL int hk_swift_last_error(void);

// Finds the method that `name` matches. With `require_unique`, several matches are
// AMBIGUOUS; without it, the first is taken. The index counts the class's own
// methods in declaration order. `kind` is one of the two kinds of name.
HK_INTERNAL bool hk_swift_find_slot(Class cls, const char *name,
                                    hk_swift_name_kind_t kind, bool require_unique,
                                    uint32_t *out_index);

typedef struct {
    void **slot;
    void *original;
    uintptr_t discriminator;
    bool prepared;
} hk_swift_slot_plan_t;

// Checks the slot without writing. PAC_MISMATCH means its value is not signed
// the way the metadata says, so a new one could not be signed either.
HK_INTERNAL bool hk_swift_prepare_slot(Class cls, uint32_t index,
                                       hk_swift_slot_plan_t *out_plan);

// Fails if the slot changed since, or if this plan may already have written it.
// *out_original is filled before the slot changes. The caller holds
// hk_ownership_lock.
HK_INTERNAL bool hk_swift_commit_slot(hk_swift_slot_plan_t *plan, void *replacement,
                                      void **out_original);

#endif
