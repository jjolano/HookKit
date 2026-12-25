#!/usr/bin/env bash
set -euo pipefail

ROOT=$(cd -- "$(dirname -- "$0")" && pwd)
cd "$ROOT"
: "${THEOS:?THEOS must point to Theos}"
PACKAGE_VERSION=$(sed -n 's/^Version: //p' packaging/layout/DEBIAN/control)
. "$ROOT/tools/release/lanes.sh"
MAKE_COMMAND=${MAKE_COMMAND:-make}
STAGE=$(mktemp -d "${TMPDIR:-/tmp}/hookkit-build.XXXXXX")
MAKE_ARGS=("THEOS_LIBRARY_PATH=$STAGE/lib")
RELEASE_DIR="$ROOT/.theos/release"
trap 'rm -rf "$STAGE"' EXIT

rm -rf "$RELEASE_DIR"
mkdir -p "$RELEASE_DIR"

run_make() {
    "$MAKE_COMMAND" "${MAKE_ARGS[@]}" "$@"
}

# Lane toolchain selection and validation live in $THEOS/bin/lane.sh. On Linux
# the new-ABI lanes need a compiler that stamps arm64e slices with the versioned
# ptrauth ABI (cpusubtype 0x80000002); setup-modern-toolchain.sh assembles one.
. "$THEOS/bin/lane.sh"

require_modern_toolchain() { theos_abi_require new "$1"; }
require_oldabi_toolchain()  { theos_abi_require old rootful-legacy; }

# Lane make wrappers: on Linux the ABI's cross toolchain replaces theos's
# default, on macOS Xcode already emits the right ABI and needs no overrides.
modern_make() {
    # shellcheck disable=SC2046 # intentional: lane args are single assignments
    "$MAKE_COMMAND" "${MAKE_ARGS[@]}" $(theos_abi_args new) "$@"
}

legacy_make() {
    if [ "$(uname -s)" = Darwin ]; then
        DEVELOPER_DIR="$OLDABI_DEVELOPER_DIR" "$MAKE_COMMAND" "${MAKE_ARGS[@]}" "$@"
    else
        # shellcheck disable=SC2046 # intentional: lane args are single assignments
        "$MAKE_COMMAND" "${MAKE_ARGS[@]}" $(theos_abi_args old) "$@"
    fi
}

write_control() {
    local profile=$1 lane_package lane_name lane_conflicts lane_provides
    local lane_arch lane_floor lane_ceiling ceiling
    hookkit_lane "$profile" || { echo "error: no control profile for $profile" >&2; return 1; }
    ceiling=
    [ -z "$lane_ceiling" ] || ceiling=", firmware (<< $lane_ceiling)"

    # The template carries the provider conflicts and a Provides line; legacy
    # provides the base package, modern lanes must omit Provides.
    local sed_args=(-E
        -e "s/^Package:.*/Package: $lane_package/"
        -e "s/^Name:.*/Name: $lane_name/"
        -e "s/firmware \(>= [^)]+\)/firmware (>= $lane_floor)$ceiling/"
        -e "s/^Architecture:.*/Architecture: $lane_arch/"
        -e "s/^(Conflicts:.*)/\\1$lane_conflicts/"
        -e "s/^(Replaces:.*)/\\1$lane_conflicts/")
    if [ -n "$lane_provides" ]; then
        sed_args+=(-e "s/^(Provides:.*)/\\1$lane_provides/")
    else
        sed_args+=(-e '/^Provides:/d')
    fi
    sed "${sed_args[@]}" packaging/layout/DEBIAN/control > "$RELEASE_DIR/control.$profile"
}

write_gum_control() {
    local profile=$1 lane_arch lane_floor
    hookkit_lane "$profile" || { echo "error: no Gum package profile for $profile" >&2; return 1; }

    printf '%s\n' \
        "Package: $HOOKKIT_GUM_PACKAGE" \
        'Name: HookKit Frida Gum Provider' \
        "Depends: $HOOKKIT_PACKAGE (= $PACKAGE_VERSION), firmware (>= $lane_floor)" \
        "Version: $PACKAGE_VERSION" \
        "Architecture: $lane_arch" \
        'Description: Optional Frida Gum provider for HookKit.' \
        'Maintainer: jjolano <jjolano@me.com>' \
        'Author: jjolano <jjolano@me.com>' \
        'Section: Development' \
        'Tag: role::developer' > "$RELEASE_DIR/control.$profile.gum"
}

copy_release_artifact() {
    local artifact=$1 name=$2
    cp -p "$artifact" "$RELEASE_DIR/$name.deb"
}

build_rootful_legacy() {
    local lane=rootful-legacy artifact
    require_oldabi_toolchain
    write_control "$lane"
    legacy_make HOOKKIT_LANE="$lane" clean
    [ -z "${HOOKKIT_SKIP_LANE_TEST:-}" ] && legacy_make HOOKKIT_LANE="$lane" test
    legacy_make HOOKKIT_LANE="$lane" package FINALPACKAGE=1 _THEOS_DEB_PACKAGE_CONTROL_PATH="$RELEASE_DIR/control.$lane"
    artifact=$(cat .theos/last_package)
    run_make check-compat COMPAT_PROFILE="$lane" COMPAT_ARTIFACT="$artifact"
    copy_release_artifact "$artifact" hookkit-rootful-legacy
}

package_modern_lane() {
    local lane=$1 artifact gum_artifact empty_layout
    write_control "$lane"
    write_gum_control "$lane"

    # The framework does not link HKGum. Build the framework product alone so
    # the core package stays small and does not fetch the Gum devkit.
    modern_make HOOKKIT_LANE="$lane" LIBRARY_NAME= package FINALPACKAGE=1 \
        _THEOS_DEB_PACKAGE_CONTROL_PATH="$RELEASE_DIR/control.$lane"
    artifact=$(cat .theos/last_package)
    copy_release_artifact "$artifact" "hookkit-$lane"

    # Stage HKGum with its own metadata. The base package owns the release
    # notices; Gum depends on that exact base version and carries none.
    empty_layout="$STAGE/empty-layout"
    mkdir -p "$empty_layout"
    modern_make HOOKKIT_LANE="$lane" FRAMEWORK_NAME= package FINALPACKAGE=1 \
        THEOS_LAYOUT_DIR="$empty_layout" THEOS_LAYOUT_DIR_NAME="$empty_layout" \
        _THEOS_DEB_PACKAGE_CONTROL_PATH="$RELEASE_DIR/control.$lane.gum"
    gum_artifact=$(cat .theos/last_package)
    copy_release_artifact "$gum_artifact" "hookkit-$lane-gum"

    run_make check-compat COMPAT_PROFILE="$lane" COMPAT_ARTIFACT="$artifact" \
        COMPAT_GUM_ARTIFACT="$gum_artifact"
}

build_modern() {
    local lane=$1
    require_modern_toolchain "$lane"
    if [ "$lane" = roothide ]; then test -d "${THEOS:?}/vendor/mod/roothide"; fi
    modern_make HOOKKIT_LANE="$lane" clean
    [ -z "${HOOKKIT_SKIP_LANE_TEST:-}" ] && modern_make HOOKKIT_LANE="$lane" test
    package_modern_lane "$lane"
}

usage() {
    printf 'usage: %s [all|%s]\n' "$0" "$(hookkit_lanes | tr ' ' '|')" >&2
}

case ${1:-all} in
    all)
        run_make test
        export HOOKKIT_SKIP_LANE_TEST=1
        # Build the old-ABI lane before modern ones; Theos's arm64e object cache
        # is shared across toolchains.
        for lane in $(hookkit_lanes); do
            if [ "$lane" = rootful-legacy ]; then build_rootful_legacy; else build_modern "$lane"; fi
        done
        ;;
    rooted) echo "error: rooted is ambiguous; use rootful-legacy or rootful-modern" >&2; exit 2 ;;
    *)
        hookkit_lane "${1:-}" || { usage; exit 2; }
        if [ "$1" = rootful-legacy ]; then build_rootful_legacy; else build_modern "$1"; fi
        ;;
esac
