ARCHS ?= armv7 armv7s arm64 arm64e
# Bare builds use the canonical 16.5 SDK. Release lanes replace ARCHS, TARGET,
# scheme and deployment from $THEOS/bin/lane.sh, which owns the lane matrix.
TARGET ?= iphone:clang:16.5:9.0

ifneq ($(HOOKKIT_LANE),)
_HK_LANE := $(THEOS)/bin/lane.sh get $(HOOKKIT_LANE)
override ARCHS := $(shell $(_HK_LANE) ARCHS)
override TARGET := $(shell $(_HK_LANE) TARGET)
override THEOS_PACKAGE_SCHEME := $(shell $(_HK_LANE) SCHEME)
ifeq ($(ARCHS),)
$(error unknown HOOKKIT_LANE '$(HOOKKIT_LANE)')
endif
_HK_DEPLOY := $(shell $(_HK_LANE) DEPLOY)
ifneq ($(_HK_DEPLOY),)
override TARGET_OS_DEPLOYMENT_VERSION := $(_HK_DEPLOY)
endif
_HK_DEPLOY_ARM64E := $(shell $(_HK_LANE) DEPLOY_ARM64E)
ifneq ($(_HK_DEPLOY_ARM64E),)
override TARGET_OS_DEPLOYMENT_VERSION_arm64e := $(_HK_DEPLOY_ARM64E)
endif
endif

THEOS_BUILD_DIR := $(CURDIR)/.theos
THEOS_LAYOUT_DIR_NAME := packaging/layout

# Host and macOS goals must work without Theos installed; everything else needs
# Theos-native variables.
HK_BENCH_TARGETS := $(patsubst tools/bench/bench_%.c,bench-%,$(wildcard tools/bench/bench_*.c))
HK_NEEDS_THEOS = $(filter-out test test-% host-archive bench bench-instruments $(HK_BENCH_TARGETS) \
	conformance macos-% check-exports check-compat,$(MAKECMDGOALS))
ifeq ($(HK_NEEDS_THEOS),)
THEOS_OBJ_DIR ?= $(CURDIR)/.theos/obj
ECHO_NOTHING ?=
ECHO_END ?=
else
include $(THEOS)/makefiles/common.mk
endif

# ld64 rejects Theos' legacy duplicate-symbol policy flag; HookKit has no
# duplicate definitions.
_THEOS_TARGET_LDFLAGS := $(subst -multiply_defined suppress,,$(_THEOS_TARGET_LDFLAGS))

FRAMEWORK_NAME = HookKit

# src/compatibility implements the v1/2.x ABI over the public plan API.
HookKit_FILES = $(wildcard src/*/*.c src/*/*.m)
HookKit_FRAMEWORKS = Foundation
HookKit_INSTALL_PATH = /Library/Frameworks
HookKit_PUBLIC_HEADERS = include/HookKit.h
HookKit_CFLAGS = -fobjc-arc -I. -Iinclude
HookKit_LDFLAGS =
# Permission model is compile-time per scheme: rootful identity, rootless
# libroot, roothide libroothide's jbroot(). <roothide.h> needs the scheme's
# THEOS_PACKAGE_SCHEME_ROOTHIDE to select the real libroothide API rather than
# roothide/stub.h, whose jbroot() resolves through libroot.
ifeq ($(THEOS_PACKAGE_SCHEME),rootless)
HookKit_CFLAGS += -DHK_ROOTLESS
else ifeq ($(THEOS_PACKAGE_SCHEME),roothide)
HookKit_CFLAGS += -DHK_ROOTHIDE
endif
# The roothide scheme module sets the .jbroot install_name after instance
# LDFLAGS; leave the install_name to it there.
ifneq ($(THEOS_PACKAGE_SCHEME),roothide)
HookKit_LDFLAGS += -install_name @rpath/HookKit.framework/HookKit
else
HookKit_LDFLAGS += -lroothide
endif
HookKit_LDFLAGS += -rpath /Library/Frameworks -rpath /usr/lib
ifneq ($(THEOS_PACKAGE_SCHEME),rootless)
HookKit_LDFLAGS += -rpath /var/jb/Library/Frameworks -rpath /var/jb/usr/lib
endif
# The package control file owns the release version; HookKit.tbd owns the
# frozen compatibility version.
HK_PACKAGE_VERSION := $(shell sed -n 's/^Version: //p' packaging/layout/DEBIAN/control)
HK_BASE_VERSION := $(firstword $(subst -, ,$(HK_PACKAGE_VERSION)))
HK_COMPAT_VERSION := $(shell sed -n 's/^compatibility-version:[[:space:]]*//p' packaging/abi/HookKit.tbd)
HookKit_LDFLAGS += -current_version $(HK_BASE_VERSION) -compatibility_version $(HK_COMPAT_VERSION)
HookKit_LDFLAGS += -exported_symbols_list $(CURDIR)/packaging/exports/export-HookKit.list

ifneq ($(HK_NEEDS_THEOS),)
include $(THEOS_MAKE_PATH)/framework.mk
endif

# Theos flattens *.h supplied through *_PUBLIC_HEADERS, so <HookKit/...> headers
# are copied here.
after-HookKit-all::
	$(ECHO_NOTHING)rm -rf "$(THEOS_OBJ_DIR)/HookKit.framework/Headers/HookKit"$(ECHO_END)
	$(ECHO_NOTHING)mkdir -p "$(THEOS_OBJ_DIR)/HookKit.framework/Headers/HookKit"$(ECHO_END)
	$(ECHO_NOTHING)sed 's/@HK_BASE_VERSION@/$(HK_BASE_VERSION)/g' packaging/resources/Info.plist > "$(THEOS_OBJ_DIR)/HookKit.framework/Info.plist"$(ECHO_END)
	$(ECHO_NOTHING)rsync -a include/HookKit/ "$(THEOS_OBJ_DIR)/HookKit.framework/Headers/HookKit/"$(ECHO_END)

# Dobby's archive hard-imports post-iOS-9 private symbols, so the iOS 9 lane
# omits it and the other arm64 providers.
ifeq ($(HOOKKIT_LANE),rootful-legacy)
# Legacy still needs libc++ for compiler-generated guards around ObjC
# function-local statics.
HookKit_LDFLAGS += -lc++
# The pre-Clang-12 Linux bundles ship no Apple iOS compiler-rt; link the
# platform runtime explicitly instead of the current toolchain's iOS-14 one.
ifeq ($(THEOS_PLATFORM_NAME),linux)
HookKit_LDFLAGS += -nodefaultlibs -lSystem
endif
else ifeq ($(filter arm64,$(ARCHS)),arm64)
arm64_CFLAGS += -DHK_ARM64_PROVIDERS
arm64e_CFLAGS += -DHK_ARM64_PROVIDERS
HookKit_LDFLAGS += -Lvendor/dobby -ldobby -lc++
endif

# HKGum: wrapper dylib statically linking the frida-gum devkit. The framework
# never links gum; the Frida backend dlopens HKGum.dylib through the provider
# adapter, keeping LGPL code out of the framework binary. The devkit has no
# armv7 slice, so HKGum is pinned to arm64/arm64e while the framework can span
# all four slices. Rootless packaging maps /usr/lib to /var/jb/usr/lib.
ifneq ($(HOOKKIT_LANE),rootful-legacy)
LIBRARY_NAME = HKGum
HKGum_FILES = vendor/gum/hkgum.c
HKGum_ARCHS = arm64 arm64e
# Only the hkgum_* wrappers are exported (export-HKGum.list); frida-gum symbols
# stay local. Gum and the wrapper both need static constructors, hence
# -no_warn_inits.
HKGum_LDFLAGS = -Lvendor/gum -lfrida-gum -exported_symbols_list $(CURDIR)/packaging/exports/export-HKGum.list -Wl,-no_warn_inits
HKGum_INSTALL_PATH = /usr/lib
ifneq ($(HK_NEEDS_THEOS),)
include $(THEOS_MAKE_PATH)/library.mk
endif

# The 76 MB Gum devkit is intentionally not tracked. Fetch its pinned,
# checksummed release assets only for a lane that builds HKGum.
before-HKGum-all::
	$(ECHO_NOTHING)bash tools/dependencies/fetch-gum.sh$(ECHO_END)
endif

# Verify every built binary exports exactly its allowlist per arch slice.
.PHONY: check-exports
check-exports:
	$(ECHO_NOTHING)bash tools/release/check_exports.sh$(ECHO_END)

# Release package check. build.sh supplies the package profile.
.PHONY: check-compat
check-compat:
	$(ECHO_NOTHING)bash tools/release/check_compat.sh $(COMPAT_PROFILE) $(COMPAT_ARTIFACT) $(COMPAT_GUM_ARTIFACT)$(ECHO_END)

# Build and stage every package-verified HookKit framework in Theos.
.PHONY: install-theos
install-theos:
	$(ECHO_NOTHING)bash tools/release/install-theos.sh$(ECHO_END)

# ---- Host tests ----
# tests/host/test_<name>.c is goal test-<name> (underscores as hyphens). Suites
# link one archive of src minus iOS bindings; a suite that defines or includes a
# source itself wins over the archive's copy.
HOST_OS ?= $(shell uname -s)

# HOOKKIT_SANITIZE=address,undefined instruments every host compile and link.
# HOOKKIT_SKIP_OBJC=1 drops the ObjC header modes on toolchains without cc1obj.
HK_SANITIZE_FLAGS = $(if $(HOOKKIT_SANITIZE),-fsanitize=$(HOOKKIT_SANITIZE) -fno-omit-frame-pointer -g)
HK_TEST_CC = clang $(HK_SANITIZE_FLAGS)
HK_TEST_CXX = clang++ $(HK_SANITIZE_FLAGS)
comma := ,
HK_HOST_DIR = $(THEOS_OBJ_DIR)/host$(HOOKKIT_SANITIZE:%=-$(subst $(comma),-,$(HOOKKIT_SANITIZE)))
HK_HOST_CFLAGS = -Wall -Wextra -Werror -std=c11 -O2 -MMD -MP
HK_HOST_LDLIBS = -lpthread -ldl $(if $(filter Darwin,$(HOST_OS)),-lobjc)
HK_HOST_SOURCES := $(filter-out src/compatibility/% src/platform/%,$(wildcard src/*/*.c)) \
	src/platform/host/HKPlatformHost.c

define HK_HOST_ARCHIVE
$(HK_HOST_DIR)/$(1)/%.o: %.c Makefile
	@mkdir -p $$(@D)
	@$(HK_TEST_CC) $(HK_HOST_CFLAGS) $(2) -c -o $$@ $$<
$(HK_HOST_DIR)/$(1)/libhookkit.a: $(HK_HOST_SOURCES:%.c=$(HK_HOST_DIR)/$(1)/%.o)
	@rm -f $$@ && ar rcs $$@ $$^
-include $(HK_HOST_SOURCES:%.c=$(HK_HOST_DIR)/$(1)/%.d)
endef

# The pac archive tags pointers in software, since the host has no PAC.
HK_HOST_LIB = $(HK_HOST_DIR)/plain/libhookkit.a
HK_HOST_PAC_LIB = $(HK_HOST_DIR)/pac/libhookkit.a
.PHONY: host-archive
host-archive: $(HK_HOST_LIB)
$(eval $(call HK_HOST_ARCHIVE,plain,))
$(eval $(call HK_HOST_ARCHIVE,pac,-DHK_PTRAUTH_TEST=1))

HK_PAC_SUITES = function_slot pointer_auth rebind_file_cache rebind_pac swift_abi
HK_HOST_SUITES := $(filter-out header_compile,$(patsubst tests/host/test_%.c,%,$(wildcard tests/host/test_*.c)))

$(HK_HOST_DIR)/test_fault_injection: HK_SUITE_FLAGS = $(if $(filter Linux,$(HOST_OS)),-Wl$(comma)--wrap=malloc$(comma)--wrap=calloc$(comma)--wrap=realloc)
# -isystem so the fixtures shadow the real <mach/mach.h> on macOS; plain -I
# would be searched after the SDK.
$(HK_HOST_DIR)/test_native_write: HK_SUITE_FLAGS = -isystem $(CURDIR)/tests/fixtures/native-vm
$(HK_PAC_SUITES:%=$(HK_HOST_DIR)/test_%): HK_SUITE_FLAGS = -DHK_PTRAUTH_TEST=1
# dladdr must find the suite's fake Swift methods by name.
$(HK_HOST_DIR)/test_swift_abi: HK_SUITE_FLAGS += -rdynamic

define HK_HOST_SUITE
$(HK_HOST_DIR)/test_$(1): tests/host/test_$(1).c $(if $(filter $(1),$(HK_PAC_SUITES)),$(HK_HOST_PAC_LIB),$(HK_HOST_LIB))
	@$(HK_TEST_CC) $(HK_HOST_CFLAGS) $$(HK_SUITE_FLAGS) -o $$@ $$< $$(filter %.a,$$^) $(HK_HOST_LDLIBS)
.PHONY: test-$(subst _,-,$(1))
test-$(subst _,-,$(1)): $(HK_HOST_DIR)/test_$(1)
	@$$<
-include $(HK_HOST_DIR)/test_$(1).d
endef
$(foreach suite,$(HK_HOST_SUITES),$(eval $(call HK_HOST_SUITE,$(suite))))

# The public headers must compile in all four language modes. The ObjC modes
# borrow declaration-only Foundation stubs.
.PHONY: test-header-compile
test-header-compile:
	@mkdir -p $(HK_HOST_DIR)
	@$(HK_TEST_CC) -Wall -Wextra -Werror -std=c11 -O2 -o $(HK_HOST_DIR)/test_header_compile_c tests/host/test_header_compile.c && $(HK_HOST_DIR)/test_header_compile_c
	@$(HK_TEST_CXX) -Wall -Wextra -Werror -std=c++17 -O2 -o $(HK_HOST_DIR)/test_header_compile_cpp tests/host/test_header_compile.cpp && $(HK_HOST_DIR)/test_header_compile_cpp
ifeq ($(HOOKKIT_SKIP_OBJC),)
	@$(HK_TEST_CC) -Wall -Wextra -Werror -std=c11 -O2 -x objective-c -D__APPLE__ -I$(CURDIR)/tests/fixtures/headers -o $(HK_HOST_DIR)/test_header_compile_m tests/host/test_header_compile.m && $(HK_HOST_DIR)/test_header_compile_m
	@$(HK_TEST_CXX) -Wall -Wextra -Werror -std=c++17 -O2 -x objective-c++ -D__APPLE__ -I$(CURDIR)/tests/fixtures/headers -o $(HK_HOST_DIR)/test_header_compile_mm tests/host/test_header_compile.mm && $(HK_HOST_DIR)/test_header_compile_mm
endif
	@echo "header compile: PASS"

.PHONY: test-migrate test-shadow-manifest test-provider-evidence
test-migrate:
	@python3 tools/test_migrate.py
test-shadow-manifest:
	@python3 tools/shadow-manifest-extract/test_extract.py
	@python3 tools/shadow-manifest-extract/test_logos_extract.py
test-provider-evidence:
	@python3 tools/provider-evidence/test_validate.py
	@python3 tools/provider-evidence/validate.py

# Needs the Logos modules a Theos install provides.
.PHONY: test-logos-generator
test-logos-generator:
	@python3 tools/logos-hookkit/test_generator.py

.PHONY: test
test: $(foreach suite,$(HK_HOST_SUITES),test-$(subst _,-,$(suite))) \
	test-header-compile test-migrate test-shadow-manifest test-provider-evidence \
	$(if $(wildcard $(THEOS)/vendor/logos/bin/lib/Logos/Util.pm),test-logos-generator)

# Runs the resolvers over a real Mach-O image, which `make test` has none of:
#   make conformance IMAGE=/path/to/libfoo.dylib SYMBOLS="malloc free"
.PHONY: conformance
conformance: $(HK_HOST_LIB)
	@test -n "$(IMAGE)" || { echo "usage: make conformance IMAGE=<mach-o> [SYMBOLS=\"a b\"]"; exit 2; }
	@$(HK_TEST_CC) $(HK_HOST_CFLAGS) -o $(HK_HOST_DIR)/macho_conformance tools/conformance/macho_conformance.c $(HK_HOST_LIB) $(HK_HOST_LDLIBS)
	@$(HK_HOST_DIR)/macho_conformance "$(IMAGE)" $(SYMBOLS)

# ---- macOS ----
# Real PAC and live hooks, run natively. The targets live in their own dylib
# because hooking one maps its page out of reach of the running test.
MACOS_ARCH ?= arm64
MACOS_CLANG ?= xcrun clang
MACOS_FLAGS = -Wall -Wextra -Werror -arch $(MACOS_ARCH)
MACOS_LIVE_FLAGS = $(MACOS_FLAGS) -O0 -fno-inline -fblocks
MACOS_LIVE_LINK = $(HK_HOST_SOURCES) src/platform/HKPlatformObjC.c \
	$(if $(filter arm64,$(MACOS_ARCH)),-Wl$(comma)-no_fixup_chains) \
	-framework Foundation -framework CoreFoundation -lpthread

.PHONY: macos-pac macos-hooks
macos-pac: MACOS_ARCH = arm64e
macos-pac:
	@mkdir -p $(HK_HOST_DIR)
	@$(MACOS_CLANG) $(MACOS_FLAGS) -std=c11 -O2 -DHK_EXPECT_NATIVE_PTRAUTH=1 -o $(HK_HOST_DIR)/macos_pointer_auth tests/host/test_pointer_auth.c src/core/HKOwnership.c src/core/HKHookSpec.c -lpthread
	@$(HK_HOST_DIR)/macos_pointer_auth

macos-hooks:
	@mkdir -p $(HK_HOST_DIR)
	@$(MACOS_CLANG) $(MACOS_LIVE_FLAGS) -dynamiclib -install_name @rpath/libHookKitLiveTargets.dylib -o $(HK_HOST_DIR)/libHookKitLiveTargets.dylib tests/macos/live_hook_targets.c
	@$(MACOS_CLANG) $(MACOS_LIVE_FLAGS) -o $(HK_HOST_DIR)/macos_live tests/macos/test_live_hooks.m $(MACOS_LIVE_LINK)
	@$(HK_HOST_DIR)/macos_live $(HK_HOST_DIR)/libHookKitLiveTargets.dylib
ifeq ($(MACOS_ARCH),arm64)
	@$(MACOS_CLANG) $(MACOS_LIVE_FLAGS) -o $(HK_HOST_DIR)/macos_live_reloc tests/macos/test_live_reloc_inline.m $(MACOS_LIVE_LINK)
	@$(HK_HOST_DIR)/macos_live_reloc $(HK_HOST_DIR)/libHookKitLiveTargets.dylib
endif

# ---- Device smokes ----
# Not part of `make test`: these link the built framework (or its sources) and
# run on a jailbroken device. Building them needs no device.
#
# Delete the old binary on the device before copying a new one. Overwriting a
# Mach-O in place that has already run leaves the kernel's cached code signature
# stale for that vnode, and AMFI SIGKILLs the next exec with no crash report.
#
# -O0 -fno-inline: an inlined or devirtualized call to a hook target never
# reaches the patched entry, and the smoke would measure nothing.
DEVICE_SDK ?= $(THEOS)/sdks/iPhoneOS16.5.sdk
DEVICE_ARCH ?= arm64
DEVICE_MIN ?= 15.0
DEVICE_LDID ?= ldid
DEVICE_FRAMEWORK_DIR ?= $(CURDIR)/.theos/obj

# arm64e uses a versioned ptrauth Mach-O ABI that Theos' bundled Linux clang
# does not emit; an executable without it (arm64e.old) runs on no modern device.
# Lane builds pass SDKBINPATH (lane.sh theos_abi_args); a bare make falls back
# to the bundled Linux cross toolchain. macOS callers pass xcrun's compilers.
MODERN_TOOLCHAIN ?= $(THEOS)/toolchain/modern/linux/iphone
DEVICE_BIN := $(or $(SDKBINPATH),$(THEOS)/toolchain/linux/iphone/bin)
DEVICE_NEEDS_MODERN := $(and $(filter Linux,$(HOST_OS)),$(filter arm64e,$(DEVICE_ARCH)))
DEVICE_CLANG ?= $(if $(DEVICE_NEEDS_MODERN),$(MODERN_TOOLCHAIN)/bin,$(DEVICE_BIN))/clang
DEVICE_LD ?= $(if $(DEVICE_NEEDS_MODERN),$(MODERN_TOOLCHAIN)/bin,$(DEVICE_BIN))/ld
DEVICE_SWIFTC ?= $(DEVICE_BIN)/swiftc

DEVICE_TARGET_FLAGS = -target $(DEVICE_ARCH)-apple-ios$(DEVICE_MIN)
DEVICE_CFLAGS = -Wall -Wextra -Werror -O0 -fno-inline $(DEVICE_TARGET_FLAGS) \
	-isysroot $(DEVICE_SDK) -I$(CURDIR)/include
DEVICE_LINK_HOOKKIT = -F$(DEVICE_FRAMEWORK_DIR) -framework HookKit -framework Foundation -lobjc \
	-rpath /Library/Frameworks -rpath /var/jb/Library/Frameworks
DEVICE_LINK_SOURCES = $(filter-out src/compatibility/%,$(wildcard src/*/*.c)) -framework CoreFoundation -lobjc \
	$(addprefix -I$(CURDIR)/src/,core engines native platform resolvers)
DEVICE_SIGN = $(DEVICE_LDID) -S$(CURDIR)/tests/device/device_smoke.entitlements

.PHONY: check-device-toolchain
check-device-toolchain:
	$(ECHO_NOTHING)$(if $(DEVICE_NEEDS_MODERN),bash $(THEOS)/bin/setup-modern-toolchain.sh --verify $(MODERN_TOOLCHAIN),:)$(ECHO_END)

# $(call DEVICE_SMOKE,goal,binary,source and flags)
define DEVICE_SMOKE
DEVICE_SMOKES += $(1)
.PHONY: $(1)
$(1): check-device-toolchain
	$$(ECHO_NOTHING)mkdir -p $$(THEOS_OBJ_DIR) && $$(DEVICE_CLANG) $$(DEVICE_CFLAGS) \
	  -o $$(THEOS_OBJ_DIR)/$(2) $(3) && $$(DEVICE_SIGN) $$(THEOS_OBJ_DIR)/$(2)$$(ECHO_END)
endef

$(eval $(call DEVICE_SMOKE,device-smoke,device_smoke,-fobjc-arc tests/device/device_smoke.m $$(DEVICE_LINK_HOOKKIT)))
$(eval $(call DEVICE_SMOKE,device-lifecycle-smoke,device_lifecycle_smoke,tests/device/device_lifecycle_smoke.c $$(DEVICE_LINK_HOOKKIT)))
$(eval $(call DEVICE_SMOKE,device-observability,device_observability,-fobjc-arc tests/device/device_observability.m -rpath @executable_path $$(DEVICE_LINK_HOOKKIT)))
$(eval $(call DEVICE_SMOKE,device-objc-smoke,device_objc_smoke,-fobjc-arc tests/device/device_objc_smoke.m $$(DEVICE_LINK_HOOKKIT)))
$(eval $(call DEVICE_SMOKE,device-swift-smoke,device_swift_smoke,tests/device/device_swift_smoke.c $$(DEVICE_LINK_HOOKKIT)))
$(eval $(call DEVICE_SMOKE,device-resolver-smoke,device_resolver_smoke,tests/device/device_resolver.c $$(DEVICE_LINK_HOOKKIT)))
$(eval $(call DEVICE_SMOKE,device-legacy-facade-smoke,device_legacy_facade_smoke,-fobjc-arc tests/device/device_legacy_facade.m $$(DEVICE_LINK_HOOKKIT)))
$(eval $(call DEVICE_SMOKE,device-rebind-adapter-smoke,device_rebind_adapter_smoke,-fobjc-arc tests/device/device_rebind_adapter.m $$(DEVICE_LINK_HOOKKIT)))
$(eval $(call DEVICE_SMOKE,device-shadow376-smoke,device_shadow376_smoke,-fobjc-arc tests/device/device_shadow376_compat.m $$(DEVICE_LINK_HOOKKIT)))
$(eval $(call DEVICE_SMOKE,device-provider-lifecycle-smoke,device_provider_lifecycle,tests/device/device_provider_lifecycle.c -I$$(CURDIR)/src/core -I$$(CURDIR)/src/engines $$(DEVICE_LINK_HOOKKIT)))
# Compiled against the fixture headers, which declare the retired v1 surface.
$(eval $(call DEVICE_SMOKE,device-legacy-abi-smoke,device_legacy_abi_smoke,-Wno-error -Wno-objc-method-access -fobjc-arc -I$$(CURDIR)/tests/fixtures/headers tests/device/device_legacy_abi.m $$(DEVICE_LINK_HOOKKIT)))
# These reach internal seams, so they link the sources instead of the framework.
$(eval $(call DEVICE_SMOKE,device-catalog-smoke,device_catalog_smoke,tests/device/device_image_catalog.c $$(DEVICE_LINK_SOURCES)))
$(eval $(call DEVICE_SMOKE,device-rebind-smoke,device_rebind_smoke,-fobjc-arc tests/device/device_rebind.m $$(DEVICE_LINK_SOURCES)))
$(eval $(call DEVICE_SMOKE,device-legacy-bridge-smoke,device_legacy_bridge,tests/device/device_legacy_bridge.c $$(DEVICE_LINK_SOURCES)))
$(eval $(call DEVICE_SMOKE,device-static-smoke,device_static_smoke,tests/device/device_static_continuation.c $$(DEVICE_LINK_SOURCES)))
# Vendor ABIs without HookKit in the way.
$(eval $(call DEVICE_SMOKE,device-provider-smoke,device_provider,tests/device/device_provider.c -I$$(CURDIR)/vendor/dobby -L$$(CURDIR)/vendor/dobby -ldobby -lc++))
$(eval $(call DEVICE_SMOKE,device-provider-alias-smoke,device_provider_alias,tests/device/device_provider_alias.c -I$$(CURDIR)/vendor/libhooker))

# Run by tools/run-native-coverage.sh.
.PHONY: device-native-coverage
device-native-coverage: device-static-smoke

# Real Swift metadata and vtable. The probe class is compiled into the smoke, so
# no system class is patched. The old-ABI toolchain ships no Swift driver (iOS
# 9-13 predates the stable ABI), so the goal exists only where one does.
#
# The Linux driver keeps its iPhoneOS runtime under its own prefix, and Swift
# 5.8 writes arm64e.old objects even though its assembly has modern ptrauth
# instructions: reassemble that assembly with the modern clang. The marker check
# fails the build if an object still lacks the versioned ABI.
DEVICE_SWIFT_RESOURCES = $(if $(filter Linux,$(HOST_OS)),-resource-dir $(THEOS)/toolchain/linux/iphone/lib/swift)
DEVICE_SWIFT = $(DEVICE_SWIFTC) $(DEVICE_TARGET_FLAGS) -sdk $(DEVICE_SDK) $(DEVICE_SWIFT_RESOURCES)
DEVICE_SWIFT_PROBE = $(THEOS_OBJ_DIR)/device_swift_real_probe.o
.PHONY: device-swift-real-smoke
device-swift-real-smoke: check-device-toolchain
	$(ECHO_NOTHING)mkdir -p $(THEOS_OBJ_DIR)$(ECHO_END)
ifneq ($(DEVICE_NEEDS_MODERN),)
	$(ECHO_NOTHING)$(DEVICE_SWIFT) -parse-as-library -module-name HKSwiftProbe -emit-assembly -o $(DEVICE_SWIFT_PROBE).s tests/device/device_swift_real_probe.swift$(ECHO_END)
	$(ECHO_NOTHING)$(DEVICE_CLANG) $(DEVICE_TARGET_FLAGS) -isysroot $(DEVICE_SDK) -c -o $(DEVICE_SWIFT_PROBE) $(DEVICE_SWIFT_PROBE).s$(ECHO_END)
else
	$(ECHO_NOTHING)$(DEVICE_SWIFT) -parse-as-library -module-name HKSwiftProbe -emit-object -o $(DEVICE_SWIFT_PROBE) tests/device/device_swift_real_probe.swift$(ECHO_END)
endif
ifeq ($(DEVICE_ARCH),arm64e)
	$(ECHO_NOTHING)test "$$(od -An -tx1 -j11 -N1 $(DEVICE_SWIFT_PROBE) | tr -d ' ')" = 80 || { echo "error: $(DEVICE_SWIFT_PROBE) is arm64e.old; configure a Swift compiler that emits the versioned ptrauth ABI" >&2; exit 1; }$(ECHO_END)
endif
	$(ECHO_NOTHING)$(DEVICE_CLANG) $(DEVICE_CFLAGS) -c -o $(THEOS_OBJ_DIR)/device_swift_real_smoke.o tests/device/device_swift_real_smoke.c$(ECHO_END)
	$(ECHO_NOTHING)$(DEVICE_SWIFT) -use-ld=$(DEVICE_LD) -F$(DEVICE_FRAMEWORK_DIR) -framework HookKit -Xlinker -rpath -Xlinker /Library/Frameworks -Xlinker -rpath -Xlinker /var/jb/Library/Frameworks -Xlinker -rpath -Xlinker /usr/lib/swift -o $(THEOS_OBJ_DIR)/device_swift_real_smoke $(THEOS_OBJ_DIR)/device_swift_real_smoke.o $(THEOS_OBJ_DIR)/device_swift_real_probe.o$(ECHO_END)
	$(ECHO_NOTHING)$(DEVICE_SIGN) $(THEOS_OBJ_DIR)/device_swift_real_smoke$(ECHO_END)
DEVICE_SMOKES += $(if $(wildcard $(DEVICE_SWIFTC)),device-swift-real-smoke)

# device-bench is left out: it needs os_signpost (iOS 12+) and its own harness.
.PHONY: device-compile-check
device-compile-check: $(DEVICE_SMOKES)
	$(ECHO_NOTHING)test -n "$(wildcard $(DEVICE_SWIFTC))" || \
	  echo "device-compile-check: no Swift driver at $(DEVICE_SWIFTC), real Swift smoke skipped"$(ECHO_END)

# ---- Benchmarks ----
BENCH_CFLAGS = -Wall -Wextra -Werror -std=c11 -O2 -D_POSIX_C_SOURCE=200809L -I. -Iinclude -Itools/bench

.PHONY: bench $(HK_BENCH_TARGETS)
bench: $(HK_BENCH_TARGETS)
$(HK_BENCH_TARGETS): $(HK_HOST_LIB)
	@$(HK_TEST_CC) $(BENCH_CFLAGS) -o $(HK_HOST_DIR)/$(subst -,_,$@) tools/bench/$(subst -,_,$@).c $(HK_HOST_LIB) -lm $(HK_HOST_LDLIBS)
	@$(HK_HOST_DIR)/$(subst -,_,$@) $(BENCH_ARGS)

# Real dyld catalog, provider enumeration, large plans; signposts for Instruments.
.PHONY: device-bench bench-instruments
device-bench: check-device-toolchain
	$(ECHO_NOTHING)mkdir -p $(THEOS_OBJ_DIR) && $(DEVICE_CLANG) $(filter-out -O0 -fno-inline,$(DEVICE_CFLAGS)) -O2 -o $(THEOS_OBJ_DIR)/device_bench tests/device/device_bench.c $(DEVICE_LINK_HOOKKIT) && $(DEVICE_SIGN) $(THEOS_OBJ_DIR)/device_bench$(ECHO_END)
bench-instruments:
	$(ECHO_NOTHING)bash $(CURDIR)/tools/bench/run_instruments.sh $(INSTRUMENTS_DEVICE) $(BENCH_ARGS)$(ECHO_END)
