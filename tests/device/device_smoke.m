#import <Foundation/Foundation.h>
#import <HookKit.h>

#include <mach/mach_time.h>
#include <stdio.h>
#include <string.h>

static int (*dobbyOriginal)(int);
static int (*nativeOriginal)(int);
static NSInteger (*messageOriginal)(id, SEL);
static int dobbyHits;
static int nativeHits;

// Replacement for the dyld trap-stub fail-soft check. It is never actually
// installed (the target is refused before dispatch), so its body is
// irrelevant; it only needs to be a valid non-NULL replacement pointer.
__attribute__((noinline)) static int dyldStubReplacement(void) {
    return 0;
}

// Every trampoline gets its own page: patching a page clears execute
// permission for the whole page and faults threads running code on it.
// The check is sequential because patching one target page faults any code
// sharing that page.
#define STRESS_TARGETS(X) \
    X(0)  X(1)  X(2)  X(3)  X(4)  X(5)  X(6)  X(7) \
    X(8)  X(9)  X(10) X(11) X(12) X(13) X(14) X(15)

#define STRESS_COUNT 16
#define STRESS_PAGE  16384
#define STRESS_PAGE_OF(p) ((uintptr_t)(p) & ~(uintptr_t)(STRESS_PAGE - 1))

static int (*stressOriginal[STRESS_COUNT])(int);
static int stressHits[STRESS_COUNT];

#define STRESS_DEFINE(n)                                                    \
    __attribute__((noinline)) static int stressTarget##n(int x) {           \
        int result = (n);                                                   \
        for(int i = 0; i < x; i++) result += i + (n);                       \
        return result;                                                      \
    }                                                                       \
    __attribute__((noinline)) static int stressReplacement##n(int x) {      \
        stressHits[n]++;                                                    \
        return stressOriginal[n](x) + 1000;                                 \
    }

STRESS_TARGETS(STRESS_DEFINE)

#define STRESS_ENTRY(n) { (void *)stressTarget##n, (void *)stressReplacement##n },

static const struct { void *target; void *replacement; } stressPairs[] = {
    STRESS_TARGETS(STRESS_ENTRY)
};

#define STRESS_CALLABLE(n) stressTarget##n,

static int (*const stressCallable[])(int) = { STRESS_TARGETS(STRESS_CALLABLE) };

// stressTargetN(4) == N + sum(i + N, i = 0..3) == 5N + 6; hooked, +1000.
static int stressWant(int n) {
    return 5 * n + 6 + 1000;
}

static BOOL stressDistinctPages(int installed) {
    for(int i = 0; i < installed; i++) {
        if(!stressOriginal[i]) {
            return NO;
        }

        for(int j = i + 1; j < installed; j++) {
            if(STRESS_PAGE_OF((void *)stressOriginal[i])
               == STRESS_PAGE_OF((void *)stressOriginal[j])) {
                return NO;
            }
        }
    }

    return YES;
}

// Pin the HookKit group: automatic routing may pick an installed provider
// whose trampolines live in its own arena.
static HKSubstitutor *nativeSubstitutor(void) {
    HKSubstitutor *substitutor = [HKSubstitutor new];
    hookkit_lib_t mask = [HKSubstitutor getAvailableSubstitutorTypes];
    for (NSDictionary *row in [HKSubstitutor getSubstitutorTypeInfo:mask]) {
        if ([row[@"id"] isEqualToString:@"HookKit"]) {
            substitutor.types = (hookkit_lib_t)[row[@"type"] longLongValue];
            return substitutor;
        }
    }
    return nil;
}

__attribute__((noinline)) static int dobbyTarget(int x) {
    int result = 0;
    for(int i = 1; i <= x; i++) result += i;
    return result;
}

__attribute__((noinline)) static int nativeTarget(int x) {
    int result = 0;
    for(int i = 0; i < x; i++) result += i * 3;
    return result;
}

__attribute__((noinline)) static int dobbyReplacement(int x) {
    dobbyHits++;
    return dobbyOriginal(x) + 100;
}

__attribute__((noinline)) static int nativeReplacement(int x) {
    nativeHits++;
    return nativeOriginal(x) + 200;
}

@interface DeviceSmokeProbe : NSObject
- (NSInteger)value;
@end

@implementation DeviceSmokeProbe
- (NSInteger)value { return 7; }
@end

static NSInteger messageReplacement(id self, SEL selector) {
    return messageOriginal(self, selector) + 3;
}

int main(void) {
    @autoreleasepool {
        setbuf(stdout, NULL);
        printf("HookKit device smoke starting\n");
        int failures = 0;
        volatile int argument = 10;

        // Both function hooks pin HookKit's relocating route; provider
        // behavior is covered by the dedicated device-provider*-smoke targets.
        HKSubstitutor *native = nativeSubstitutor();
        if (!native) {
            printf("Native backend: FAIL unavailable\n");
            return 1;
        }
        hookkit_status_t status = [native hookFunction:(void *)dobbyTarget
            withReplacement:(void *)dobbyReplacement outOldPtr:(void **)&dobbyOriginal];
        int dobbyValue = dobbyTarget(argument);
        BOOL dobbyOK = status == HK_OK &&
            dobbyOriginal && dobbyHits == 1 && dobbyValue == 155 && dobbyOriginal(argument) == 55;
        printf("Dobby: %s status=%d original=%p hits=%d value=%d\n",
            dobbyOK ? "PASS" : "FAIL", status, dobbyOriginal, dobbyHits, dobbyValue);
        failures += !dobbyOK;

        status = [native hookFunction:(void *)nativeTarget
            withReplacement:(void *)nativeReplacement outOldPtr:(void **)&nativeOriginal];
        int nativeValue = nativeTarget(argument);
        BOOL nativeOK = status == HK_OK &&
            nativeOriginal && nativeHits == 1 && nativeValue == 335 && nativeOriginal(argument) == 135;
        printf("Native: %s status=%d original=%p hits=%d value=%d\n",
            nativeOK ? "PASS" : "FAIL", status, nativeOriginal, nativeHits, nativeValue);
        failures += !nativeOK;

        HKSubstitutor *message = [HKSubstitutor new];
        status = [message hookMessageInClass:DeviceSmokeProbe.class withSelector:@selector(value)
            withReplacement:(void *)messageReplacement outOldPtr:(void **)&messageOriginal];
        NSInteger messageValue = [[DeviceSmokeProbe new] value];
        BOOL messageOK = status == HK_OK && messageOriginal && messageValue == 10;
        printf("Message: %s status=%d original=%p value=%ld\n",
            messageOK ? "PASS" : "FAIL", status, messageOriginal, (long)messageValue);
        failures += !messageOK;

        uint32_t entry = 0;
        memcpy(&entry, (const void *)nativeTarget, sizeof(entry));
        BOOL entryOK = (entry & 0xFC000000u) == 0x14000000u;  // B
        printf("Entry patch: %s insn=0x%08x\n", entryOK ? "PASS" : "FAIL", entry);
        failures += !entryOK;

        HKSubstitutor *stress = nativeSubstitutor();
        int installed = 0;
        BOOL stressOK = YES;

        for(int i = 0; i < STRESS_COUNT; i++) {
            if([stress hookFunction:stressPairs[i].target
                withReplacement:stressPairs[i].replacement
                outOldPtr:(void **)&stressOriginal[i]] != HK_OK) {
                stressOK = NO;
                break;
            }

            installed++;
        }

        // Each hook must still work after later hooks are installed.
        for(int i = 0; stressOK && i < installed; i++) {
            if(stressCallable[i](4) != stressWant(i) || stressHits[i] != 1) {
                printf("Multi-hook: hook %d wrong (got %d want %d hits %d)\n",
                    i, stressCallable[i](4), stressWant(i), stressHits[i]);
                stressOK = NO;
            }
        }

        printf("Multi-hook: %s installed=%d/%d\n",
            stressOK ? "PASS" : "FAIL", installed, STRESS_COUNT);
        failures += !stressOK;

        BOOL pagesOK = installed > 1 && stressDistinctPages(installed);
        printf("Trampoline pages: %s (%d trampolines, %s)\n",
            pagesOK ? "PASS" : "FAIL", installed,
            pagesOK ? "all on distinct pages" : "SHARING pages — the old arena is back");
        failures += !pagesOK;

        // The dyld shared cache stubs private APIs (dyld_image_get_installname
        // and friends) with an instruction that raises SIGTRAP, so hooking one
        // must return HK_ERR instead of crashing. Both are version-dependent:
        // skip the checks when the symbol does not resolve.
        HKSubstitutor *dyld = [HKSubstitutor defaultSubstitutor];
        uint64_t lookupStart = mach_absolute_time();
        void *dyldSym = [dyld findSymbolInImage:NULL symbolName:@"dyld_image_get_installname"];
        uint64_t lookupNanos = mach_absolute_time() - lookupStart;
        printf("Dyld lookup: %s addr=%p took %.1fms\n",
            dyldSym ? "resolved" : "unresolved (skipping)", dyldSym, lookupNanos / 1000000.0);

        if(dyldSym) {
            BOOL lookupOK = lookupNanos < 1000000000ull;
            printf("Dyld lookup speed: %s\n", lookupOK ? "PASS" : "FAIL");
            failures += !lookupOK;

            // A trap entry must fail soft with HK_ERR; real code may succeed.
            void *stubOriginal = NULL;
            status = [dyld hookFunction:dyldSym
                withReplacement:(void *)dyldStubReplacement
                outOldPtr:(void **)&stubOriginal];
            uint32_t entry = 0;
            memcpy(&entry, dyldSym, sizeof(entry));
            BOOL entryIsTrap = ((entry & 0xFFE0001Fu) == 0xD4200000u)    // BRK
                || ((entry & 0xFFE0001Fu) == 0xD4400000u)                // HLT
                || ((entry & 0xFFFF0000u) == 0u);                        // UDF
            BOOL failSoftOK = entryIsTrap
                ? (status == HK_ERR || status == HK_ERR_NOT_SUPPORTED) && stubOriginal == NULL
                : (status == HK_OK || status == HK_ERR || status == HK_ERR_NOT_SUPPORTED);
            printf("Dyld trap stub: %s status=%d original=%p entry=0x%08x (%s)\n",
                failSoftOK ? "PASS" : "FAIL", status, stubOriginal, entry,
                entryIsTrap ? "trap" : "real code");
            failures += !failSoftOK;
        }

        printf("HOOKKIT DEVICE SMOKE: %s failures=%d\n", failures ? "FAIL" : "PASS", failures);
        return failures ? 1 : 0;
    }
}
