// Scalar types shared by the Objective-C compatibility umbrella and the C
// bridge. C-compatible so HKLegacyFacade.c and <HookKit.h> agree on one
// definition.

#ifndef hookkit_legacy_types_h
#define hookkit_legacy_types_h

typedef enum {
    HK_OK = 0,
    HK_ERR = (1 << 0),
    HK_ERR_NOT_SUPPORTED = (1 << 1),
    HK_ERR_INVALID_ARGUMENT = (1 << 2),
    HK_ERR_PARTIAL = (1 << 3)
} hookkit_status_t;

typedef enum {
    HK_LIB_NONE = 0,
    HK_LIB_ELLEKIT = (1 << 0),
    HK_LIB_FISHHOOK = (1 << 1),
    HK_LIB_SUBSTRATE = (1 << 2),
    HK_LIB_SUBSTITUTE = (1 << 3),
    HK_LIB_NATIVE = (1 << 4),
    HK_LIB_DOBBY = (1 << 5),
    HK_LIB_FRIDA = (1 << 6),
    HK_LIB_SWIFT = (1 << 7),
    HK_LIB_LITEHOOK = (1 << 8)
} hookkit_lib_t;

typedef const struct HKImage *HKImageRef;

#endif // hookkit_legacy_types_h
