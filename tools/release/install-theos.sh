#!/usr/bin/env bash
# Build lane(s) and stage each package-verified framework in Theos.
# Usage: install-theos.sh [lane]
#   no argument  -> build and install every lane
#   <lane>       -> build and install only that lane
set -euo pipefail

ROOT=$(cd -- "$(dirname -- "$0")/../.." && pwd)
: "${THEOS:?THEOS must point to Theos}"
. "$ROOT/tools/release/lanes.sh"

# A parent `make` that has already included Theos exports computed state for
# its own target. Each lane below must calculate that state afresh.
if [ "${HOOKKIT_THEOS_INSTALL_CLEAN_ENV:-}" != 1 ]; then
    clean_env=(env -i "PATH=$PATH" "HOME=${HOME:-/tmp}" "THEOS=$THEOS"
               "TMPDIR=${TMPDIR:-/tmp}" HOOKKIT_THEOS_INSTALL_CLEAN_ENV=1)
    for variable in MODERN_TOOLCHAIN OLDABI_TOOLCHAIN OLDABI_SDKS OLDABI_DEVELOPER_DIR DEVELOPER_DIR MAKE_COMMAND; do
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

    if [ -e "$destination" ] || [ -L "$destination" ]; then
        backup="$staging/previous"
        mv "$destination" "$backup"
    fi
    if ! mv "$staging/HookKit.framework" "$destination"; then
        [ -z "$backup" ] || mv "$backup" "$destination"
        rm -rf "$staging"
        return 1
    fi

    rm -rf "$staging"
}

install_lane() {
    local lane=$1 artifact=$2 payload=$3 destination=$4 root framework
    root="$tmp/$lane"
    "$DPKG_DEB" -x "$ROOT/.theos/release/$artifact" "$root"
    framework="$root/$payload"
    install_framework "$framework" "$THEOS_LIB/$destination"
    printf 'Installed %s: %s\n' "$lane" "$THEOS_LIB/$destination"
}

install_logos_generator() {
    local src="$ROOT/tools/logos-hookkit/lib/Logos/Generator/hookkit"
    local dst="$THEOS/vendor/logos/bin/lib/Logos/Generator/hookkit"
    rm -rf "$dst"
    mkdir -p "$(dirname "$dst")"
    cp -R "$src" "$dst"
    diff -r "$src" "$dst" >/dev/null || {
        echo "error: failed to verify $dst" >&2
        return 1
    }
    printf 'Installed hookkit generator: %s\n' "$dst"

    local logos_src="$ROOT/tools/logos-hookkit/logos.pl"
    local logos_dst="$THEOS/vendor/logos/bin/logos.pl"
    cp -p "$logos_src" "$logos_dst"
    cmp -s "$logos_src" "$logos_dst" || {
        echo "error: failed to verify $logos_dst" >&2
        return 1
    }
    printf 'Installed hookkit logos.pl: %s\n' "$logos_dst"
}

install_one_lane() {
    local lane_payload lane_destination
    hookkit_lane "$1" || { echo "error: unknown lane: $1" >&2; return 1; }
    install_lane "$1" "hookkit-$1.deb" "$lane_payload" "$lane_destination"
}

cd "$ROOT"

usage() {
    printf 'usage: %s [%s]\n' "$0" "$(hookkit_lanes | tr ' ' '|')" >&2
    echo '       (no argument builds and installs every lane)' >&2
}

case "${1:-all}" in
    all)
        failures=0
        installed=0
        # Host tests are identical for every lane; run them once.
        (cd "$ROOT" && "${MAKE_COMMAND:-make}" test)
        export HOOKKIT_SKIP_LANE_TEST=1
        for lane in $(hookkit_lanes); do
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
    *)
        hookkit_lane "$1" || { usage; exit 2; }
        ./build.sh "$1"
        install_one_lane "$1"
        install_logos_generator
        ;;
esac
