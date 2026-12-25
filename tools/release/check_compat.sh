#!/usr/bin/env bash
# Verify packaged products, slices, deployment targets, and notices without
# modifying Mach-O files.
set -euo pipefail

ROOT=$(cd -- "$(dirname -- "$0")/../.." && pwd)
PACKAGE_VERSION=$(sed -n 's/^Version: //p' "$ROOT/packaging/layout/DEBIAN/control")
PROFILE=${1:-}
ARTIFACT=${2:-}
GUM_ARTIFACT=${3:-}
. "$ROOT/tools/release/lanes.sh"
. "$ROOT/tools/release/tools.sh"

usage() {
    printf 'usage: %s %s CORE.deb [GUM.deb]\n' "$0" "$(hookkit_lanes | tr ' ' '|')" >&2
}

hookkit_lane "$PROFILE" || { usage; exit 2; }
# Binary architectures, deployment targets and arm64e ABI share one source with
# the build: $THEOS/bin/lane.sh.
. "${THEOS:?THEOS must point to Theos}/bin/lane.sh"
package=$lane_package
package_arch=$lane_arch
floor=$lane_floor
ceiling=$lane_ceiling
lane_target=$(theos_lane_field "$PROFILE" TARGET)
lane_min=$(theos_lane_field "$PROFILE" DEPLOY)
lane_arm64e_min=$(theos_lane_field "$PROFILE" DEPLOY_ARM64E)
lane_sdk=$(printf '%s\n' "$lane_target" | cut -d: -f3)
[ -n "$lane_min" ] || lane_min=$(printf '%s\n' "$lane_target" | cut -d: -f4)
[ -n "$lane_arm64e_min" ] || lane_arm64e_min=$lane_min
case "$(theos_lane_field "$PROFILE" ABI)" in
    old) arm64e_abi=00 ;;
    new) arm64e_abi=80 ;;
esac
hookkit_expected=
for arch in $(theos_lane_field "$PROFILE" ARCHS); do
    min=$lane_min
    [ "$arch" != arm64e ] || min=$lane_arm64e_min
    hookkit_expected="${hookkit_expected:+$hookkit_expected,}$arch=$min"
done
hookkit_install_name=$lane_install_name
if [ "$PROFILE" = rootful-legacy ]; then
    gum_package=
    gum_arch=
    gum_expected=
else
    gum_package=$HOOKKIT_GUM_PACKAGE
    gum_arch=$lane_arch
    gum_expected=$hookkit_expected
fi

[ -f "$ARTIFACT" ] || { echo "error: artifact not found: $ARTIFACT" >&2; exit 2; }
if [ -n "$gum_package" ]; then
    [ -f "$GUM_ARTIFACT" ] || { echo "error: Gum artifact not found: $GUM_ARTIFACT" >&2; exit 2; }
elif [ -n "$GUM_ARTIFACT" ]; then
    echo "error: legacy package must not have a Gum artifact" >&2
    exit 2
fi

DPKG_DEB=$(find_tool 'path xcrun theos' dpkg-deb) || { echo "error: dpkg-deb not found" >&2; exit 1; }
LIPO=$(find_tool 'path xcrun theos' lipo llvm-lipo) || { echo "error: lipo not found" >&2; exit 1; }
OD=$(find_tool 'path xcrun theos' od) || { echo "error: od not found" >&2; exit 1; }
VTOOL=$(find_tool 'path xcrun theos' vtool || true)
OTOOL=$(find_tool 'path xcrun theos' otool || true)
OBJDUMP=$(find_tool 'path xcrun theos' llvm-objdump || true)
[ -n "$OTOOL$OBJDUMP" ] || { echo "error: otool or llvm-objdump is required" >&2; exit 1; }

tmp=$(mktemp -d "${TMPDIR:-/tmp}/hookkit-compat.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
"$DPKG_DEB" -x "$ARTIFACT" "$tmp/root"

case "$lane_payload" in
    var/jb/*) notice_prefix=var/jb ;;
    *) notice_prefix= ;;
esac
NOTICES="$ROOT/packaging/layout/usr/share/doc/hookkit"

check_notice_tree() {
    local installed=$1/$notice_prefix/usr/share/doc/hookkit
    diff -r "$NOTICES" "$installed" >/dev/null || {
        echo "FAIL package release notices differ from $NOTICES" >&2
        return 1
    }
}

actual_package=$("$DPKG_DEB" -f "$ARTIFACT" Package)
actual_arch=$("$DPKG_DEB" -f "$ARTIFACT" Architecture)
actual_version=$("$DPKG_DEB" -f "$ARTIFACT" Version)
depends=$("$DPKG_DEB" -f "$ARTIFACT" Depends)
[ "$actual_package" = "$package" ] || { echo "FAIL package '$actual_package' != '$package'" >&2; exit 1; }
[ "$actual_arch" = "$package_arch" ] || { echo "FAIL architecture '$actual_arch' != '$package_arch'" >&2; exit 1; }
[ "$actual_version" = "$PACKAGE_VERSION" ] || { echo "FAIL version '$actual_version' != '$PACKAGE_VERSION'" >&2; exit 1; }
grep -Fq "firmware (>= $floor)" <<< "$depends" || {
    echo "FAIL package dependency does not require firmware >= $floor" >&2; exit 1;
}
[ -z "$ceiling" ] || grep -Fq "firmware (<< $ceiling)" <<< "$depends" || {
    echo "FAIL package dependency does not require firmware << $ceiling" >&2; exit 1;
}

conflict_package=${lane_conflicts#, }
if [ "$PROFILE" = rootful-legacy ]; then
    conflict_fields='Conflicts Replaces Provides'
else
    conflict_fields='Conflicts Replaces'
fi
for field in $conflict_fields; do
    field_value=$("$DPKG_DEB" -f "$ARTIFACT" "$field")
    grep -Fq "$conflict_package" <<< "$field_value" || {
        echo "FAIL package $field does not include $conflict_package" >&2
        exit 1
    }
done

HOOKKIT=$(find "$tmp/root" -path '*/HookKit.framework/HookKit' -type f -print)
[ "$(printf '%s\n' "$HOOKKIT" | sed '/^$/d' | wc -l | tr -d ' ')" = 1 ] || {
    echo "FAIL package must contain exactly one expected framework binary" >&2; exit 1;
}
framework=$(dirname "$HOOKKIT")
diff -r "$ROOT/include" "$framework/Headers" || {
    echo "FAIL package headers differ from include/" >&2; exit 1;
}
python3 - "$framework/Info.plist" "${PACKAGE_VERSION%%-*}" <<'PY' || exit 1
import plistlib
import sys

with open(sys.argv[1], "rb") as file:
    plist = plistlib.load(file)
if {plist["CFBundleVersion"], plist["CFBundleShortVersionString"]} != {sys.argv[2]}:
    raise SystemExit("FAIL Info.plist does not have the release version")
PY
HKGUM=$(find "$tmp/root" -name HKGum.dylib -type f -print)
if [ -n "$HKGUM" ]; then
    echo "FAIL core package must not contain HKGum.dylib" >&2
    exit 1
fi

check_notice_tree "$tmp/root"

dump_headers() {
    if [ -n "$OTOOL" ]; then
        "$OTOOL" -l "$1"
    else
        "$OBJDUMP" --macho --all-headers "$1"
    fi
}

load_commands() {
    local slice=$1 raw
    if [ -n "$VTOOL" ]; then
        raw=$("$VTOOL" -show-build "$slice" 2>/dev/null || true)
        if grep -qE '^[[:space:]]*minos[[:space:]]' <<< "$raw"; then
            printf '%s\n' "$raw"
            return
        fi
    fi
    dump_headers "$slice" | awk '
        /cmd LC_BUILD_VERSION|cmd LC_VERSION_MIN_IPHONEOS/ { lines = 6 }
        lines > 0 { print; lines-- }
    '
}

check_binary() {
    local bin=$1 expected=$2 scratch=${3:-$tmp} expected_install_name=${4:-} actual_archs expected_archs item arch wanted slice output actual sdk abi install_name
    echo "lipo -info $bin"
    "$LIPO" -info "$bin"
    actual_archs=$("$LIPO" -archs "$bin" | tr ' ' '\n' | sort | xargs)
    expected_archs=$(printf '%s' "$expected" | tr ',' '\n' | cut -d= -f1 | sort | xargs)
    [ "$actual_archs" = "$expected_archs" ] || {
        echo "FAIL $bin architectures '$actual_archs' != '$expected_archs'" >&2
        return 1
    }

    for item in ${expected//,/ }; do
        arch=${item%%=*}
        wanted=${item#*=}
        slice="$scratch/$arch-$(basename "$bin")"
        "$LIPO" -thin "$arch" "$bin" -output "$slice"
        output=$(load_commands "$slice")
        echo "$bin [$arch]"
        printf '%s\n' "$output"
        actual=$(printf '%s\n' "$output" | awk '
            /cmd LC_BUILD_VERSION/ { mode = "build"; next }
            mode == "build" && $1 == "minos" { print $2; exit }
            /cmd LC_VERSION_MIN_IPHONEOS/ { mode = "legacy"; next }
            mode == "legacy" && $1 == "version" { print $2; exit }
            $1 == "minos" { print $2; exit }
        ')
        [ "$actual" = "$wanted" ] || {
            echo "FAIL $bin [$arch] minimum iOS '$actual' != '$wanted'" >&2
            return 1
        }
        if [ "$PROFILE:$arch" = rootful-legacy:arm64e ]; then
            sdk=$(printf '%s\n' "$output" | awk '$1 == "sdk" { print $2; exit }')
            [ "$sdk" = "$lane_sdk" ] || {
                echo "FAIL $bin [$arch] SDK '$sdk' != Xcode 11.7 SDK $lane_sdk" >&2
                return 1
            }
        fi
        if [ "$arch" = arm64e ]; then
            abi=$("$OD" -An -tx1 -j11 -N1 "$slice" | tr -d '[:space:]')
            [ "$abi" = "$arm64e_abi" ] || {
                echo "FAIL $bin [$arch] arm64e ABI '$abi' != '$arm64e_abi'" >&2
                return 1
            }
            echo "PASS $bin [$arch] arm64e ABI $abi"
        fi
        if [ -n "$expected_install_name" ]; then
            install_name=$(dump_headers "$slice" | awk '
                /cmd LC_ID_DYLIB/ { found = 1; next }
                found && $1 == "name" { print $2; exit }
            ')
            [ "$install_name" = "$expected_install_name" ] || {
                echo "FAIL $bin [$arch] LC_ID_DYLIB '$install_name' != '$expected_install_name'" >&2
                return 1
            }
            echo "PASS $bin [$arch] LC_ID_DYLIB $install_name"
        fi
        echo "PASS $bin [$arch] iOS $actual+"
    done
}

check_gum_package() {
    local gum_root actual_package actual_arch actual_version depends field expected_path hkgum_rel count actual_files expected_files
    [ -n "$gum_package" ] || return 0

    gum_root="$tmp/gum"
    "$DPKG_DEB" -x "$GUM_ARTIFACT" "$gum_root"
    actual_package=$("$DPKG_DEB" -f "$GUM_ARTIFACT" Package)
    actual_arch=$("$DPKG_DEB" -f "$GUM_ARTIFACT" Architecture)
    actual_version=$("$DPKG_DEB" -f "$GUM_ARTIFACT" Version)
    depends=$("$DPKG_DEB" -f "$GUM_ARTIFACT" Depends)
    [ "$actual_package" = "$gum_package" ] || {
        echo "FAIL Gum package '$actual_package' != '$gum_package'" >&2; return 1;
    }
    [ "$actual_arch" = "$gum_arch" ] || {
        echo "FAIL Gum architecture '$actual_arch' != '$gum_arch'" >&2; return 1;
    }
    [ "$actual_version" = "$PACKAGE_VERSION" ] || {
        echo "FAIL Gum version '$actual_version' != '$PACKAGE_VERSION'" >&2; return 1;
    }
    grep -Fq "$HOOKKIT_PACKAGE (= $PACKAGE_VERSION)" <<< "$depends" || {
        echo "FAIL Gum package must depend on the matching HookKit package" >&2; return 1;
    }
    grep -Fq "firmware (>= $floor)" <<< "$depends" || {
        echo "FAIL Gum package must require firmware >= $floor" >&2; return 1;
    }
    for field in Recommends Conflicts Replaces Provides; do
        [ -z "$("$DPKG_DEB" -f "$GUM_ARTIFACT" "$field" 2>/dev/null || true)" ] || {
            echo "FAIL Gum package must not declare $field" >&2; return 1;
        }
    done
    [ -z "$(find "$gum_root" -path '*/HookKit.framework/*' -print)" ] || {
        echo "FAIL Gum package must not contain HookKit.framework" >&2; return 1;
    }
    hkgum_rel="${notice_prefix:+$notice_prefix/}usr/lib/HKGum.dylib"
    expected_path="$gum_root/$hkgum_rel"
    [ -f "$expected_path" ] || {
        echo "FAIL Gum package is missing $expected_path" >&2; return 1;
    }
    count=$(find "$gum_root" -name HKGum.dylib -type f -print | sed '/^$/d' | wc -l | tr -d ' ')
    [ "$count" = 1 ] || {
        echo "FAIL Gum package must contain exactly one HKGum.dylib" >&2; return 1;
    }
    actual_files=$(find "$gum_root" -type f -print | sed "s|^$gum_root/||" | sort)
    expected_files=$hkgum_rel
    [ "$actual_files" = "$expected_files" ] || {
        echo "FAIL Gum package must contain only HKGum.dylib" >&2; return 1;
    }
    echo "Gum package: $actual_package ($actual_arch), firmware >= $floor"
    check_binary "$expected_path" "$gum_expected" "$gum_root"
    bash "$ROOT/tools/release/check_exports.sh" "$expected_path"
}

echo "Package: $actual_package ($actual_arch), firmware >= $floor"
check_binary "$HOOKKIT" "$hookkit_expected" "$tmp" "$hookkit_install_name"
bash "$ROOT/tools/release/check_exports.sh" "$HOOKKIT"
check_gum_package
echo "OK: $PROFILE artifacts have exactly the expected products, metadata, notices, slices, and exports"
