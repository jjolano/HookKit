#!/usr/bin/env bash
# Build lane(s) and stage each package-verified framework in Theos.
# Usage: install-theos.sh [lane]
#   no argument  -> build and install all four lanes (unchanged default)
#   <lane>       -> build and install only that lane
#                   (rootful-legacy | rootful-modern | rootless | roothide)
set -euo pipefail

ROOT=$(cd -- "$(dirname -- "$0")/../.." && pwd)
: "${THEOS:?THEOS must point to Theos}"

# A parent `make` that has already included Theos exports computed state for
# its own target. Each lane below must calculate that state afresh.
if [ "${HOOKKIT_THEOS_INSTALL_CLEAN_ENV:-}" != 1 ]; then
    clean_env=(env -i "PATH=$PATH" "HOME=${HOME:-/tmp}" "THEOS=$THEOS"
               "TMPDIR=${TMPDIR:-/tmp}" HOOKKIT_THEOS_INSTALL_CLEAN_ENV=1)
    for variable in MODERN_TOOLCHAIN OLDABI_TOOLCHAIN OLDABI_SDKS OLDABI_DEVELOPER_DIR DEVELOPER_DIR; do
        [ -z "${!variable:-}" ] || clean_env+=("$variable=${!variable}")
    done
    exec "${clean_env[@]}" bash "$0" "$@"
fi
THEOS_LIB="$THEOS/lib"

DPKG_DEB=$(command -v dpkg-deb) || {
    echo "error: dpkg-deb is required" >&2
    exit 1
}

tmp=$(mktemp -d "${TMPDIR:-/tmp}/hookkit-theos-install.XXXXXX")
trap 'rm -rf "$tmp"' EXIT

verify_framework() {
    local framework=$1
    [ -f "$framework/HookKit" ] || {
        echo "error: missing framework binary: $framework/HookKit" >&2
        return 1
    }
    [ -d "$framework/Headers" ] || {
        echo "error: missing framework Headers/: $framework" >&2
        return 1
    }
    [ -f "$framework/Headers/HookKit.h" ] || {
        echo "error: missing framework header: $framework/Headers/HookKit.h" >&2
        return 1
    }
    [ -f "$framework/Headers/HookKit/HookKit.h" ] || {
        echo "error: missing framework header: $framework/Headers/HookKit/HookKit.h" >&2
        return 1
    }
    [ -f "$framework/Headers/HookKit/HookKitLegacyTypes.h" ] || {
        echo "error: missing framework header: $framework/Headers/HookKit/HookKitLegacyTypes.h" >&2
        return 1
    }
}

install_framework() {
    local source=$1 destination=$2 parent staging backup=
    parent=$(dirname "$destination")
    mkdir -p "$parent"
    [ ! -e "$destination" ] || [ -d "$destination" ] || {
        echo "error: refusing to replace non-directory $destination" >&2
        return 1
    }

    staging=$(mktemp -d "$parent/.hookkit-install.XXXXXX")
    cp -R "$source" "$staging/HookKit.framework"
    verify_framework "$staging/HookKit.framework"

    if [ -e "$destination" ] || [ -L "$destination" ]; then
        backup="$staging/previous"
        mv "$destination" "$backup"
    fi
    if ! mv "$staging/HookKit.framework" "$destination"; then
        [ -z "$backup" ] || mv "$backup" "$destination"
        rm -rf "$staging"
        return 1
    fi

    verify_framework "$destination"
    cmp -s "$source/HookKit" "$destination/HookKit"
    cmp -s "$source/Headers/HookKit.h" "$destination/Headers/HookKit.h"
    cmp -s "$source/Headers/HookKit/HookKit.h" "$destination/Headers/HookKit/HookKit.h"
    rm -rf "$staging"
}

install_lane() {
    local lane=$1 artifact=$2 payload=$3 destination=$4 root framework
    root="$tmp/$lane"
    "$DPKG_DEB" -x "$ROOT/.theos/release/$artifact" "$root"
    framework="$root/$payload"
    verify_framework "$framework"
    install_framework "$framework" "$THEOS_LIB/$destination"
    printf 'Installed %s: %s\n' "$lane" "$THEOS_LIB/$destination"
}

install_logos_generator() {
    local src="$ROOT/tools/logos-hookkit/lib/Logos/Generator/hookkit"
    local dst="$THEOS/vendor/logos/bin/lib/Logos/Generator/hookkit"
    if [ ! -d "$src" ]; then
        echo "warning: hookkit generator source not found at $src (skipping)" >&2
        return 0
    fi
    mkdir -p "$dst"
    for f in Generator.pm Method.pm Function.pm Class.pm Group.pm Subclass.pm; do
        if [ ! -f "$src/$f" ]; then
            echo "error: missing generator file $src/$f" >&2
            return 1
        fi
        cp -p "$src/$f" "$dst/$f"
        cmp -s "$src/$f" "$dst/$f" || {
            echo "error: failed to verify $dst/$f" >&2
            return 1
        }
    done
    printf 'Installed hookkit generator: %s\n' "$dst"

    # The logos.pl patch (hookkit:allow_inherited attribute + hook_inheritance
    # config) lives in the repo so consumers get it too. Installed with the
    # generator, verified like the .pm files.
    local logos_src="$ROOT/tools/logos-hookkit/logos.pl"
    local logos_dst="$THEOS/vendor/logos/bin/logos.pl"
    if [ -f "$logos_src" ]; then
        cp -p "$logos_src" "$logos_dst"
        cmp -s "$logos_src" "$logos_dst" || {
            echo "error: failed to verify $logos_dst" >&2
            return 1
        }
        printf 'Installed hookkit logos.pl: %s\n' "$logos_dst"
    fi
}

# Single source of truth for lane -> (deb, deb payload path, $THEOS/lib
# destination). Shadow resolves the destination at link time, so it must not
# drift from build.sh's packaging.
install_one_lane() {
    case "$1" in
    rootful-modern) install_lane rootful-modern hookkit-rootful-modern.deb Library/Frameworks/HookKit.framework HookKit.framework ;;
    rootful-legacy) install_lane rootful-legacy hookkit-rootful-legacy.deb Library/Frameworks/HookKit.framework iphone/rootful-legacy/HookKit.framework ;;
    rootless)       install_lane rootless hookkit-rootless.deb var/jb/Library/Frameworks/HookKit.framework iphone/rootless/HookKit.framework ;;
    roothide)       install_lane roothide hookkit-roothide.deb Library/Frameworks/HookKit.framework iphone/roothide/HookKit.framework ;;
    *) echo "error: unknown lane: $1" >&2; return 1 ;;
    esac
}

cd "$ROOT"

# Optional lane argument: build and install only that lane, so a CI runner that
# can build only some lanes (Linux old-ABI legacy vs macOS new-ABI modern lanes)
# does not have to produce the others' .debs. No argument builds+installs all
# *possible* lanes — skips lanes whose toolchain is missing rather than failing the
# whole install (see `build.sh` per-lane requirements).
case "${1:-all}" in
    all)
        failures=0
        installed=0
        # Host tests use the host clang and are identical for every lane, so
        # run them once here instead of once per lane (~3x redundant test
        # time cut). HOOKKIT_SKIP_LANE_TEST skips the per-lane `make test`.
        (cd "$ROOT" && make test)
        export HOOKKIT_SKIP_LANE_TEST=1
        for lane in rootful-legacy rootful-modern rootless roothide; do
            if ./build.sh "$lane"; then
                if install_one_lane "$lane"; then
                    installed=$((installed+1))
                else
                    echo "warning: failed to install $lane (skipping)" >&2
                    failures=$((failures+1))
                fi
            else
                echo "warning: failed to build $lane (skipping)" >&2
                failures=$((failures+1))
            fi
        done
        install_logos_generator
        if [ "$installed" -eq 0 ]; then
            echo "error: no lanes installed" >&2
            exit 1
        fi
        if [ "$failures" -gt 0 ]; then
            echo "Installed $installed lane(s), $failures lane(s) skipped (toolchain missing)" >&2
        fi
        ;;
    rootful-legacy|rootful-modern|rootless|roothide)
        ./build.sh "$1"
        install_one_lane "$1"
        install_logos_generator
        ;;
    *)
        echo "usage: $0 [rootful-legacy|rootful-modern|rootless|roothide]" >&2
        echo "       (no argument builds and installs all four lanes)" >&2
        exit 2
        ;;
esac
