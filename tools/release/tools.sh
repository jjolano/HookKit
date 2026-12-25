#!/usr/bin/env bash
# Find tools in PATH, Xcode, or the installed Theos toolchains.
find_tool() {
    local order=$1 name source candidate dir
    shift
    for name in "$@"; do
        for source in $order; do
            case "$source" in
                path)
                    candidate=$(type -P "$name" 2>/dev/null || true)
                    [ -n "$candidate" ] && [ -x "$candidate" ] && { printf '%s\n' "$candidate"; return; }
                    ;;
                xcrun)
                    candidate=$(xcrun --find "$name" 2>/dev/null || true)
                    [ -n "$candidate" ] && [ -x "$candidate" ] && { printf '%s\n' "$candidate"; return; }
                    ;;
                theos)
                    for dir in "${THEOS:-/nonexistent}"/toolchain/*/bin \
                               "${THEOS:-/nonexistent}"/toolchain/*/*/bin \
                               "${THEOS:-/nonexistent}"/toolchain/*/*/*/bin; do
                        [ -x "$dir/$name" ] && { printf '%s\n' "$dir/$name"; return; }
                    done
                    ;;
            esac
        done
    done
    return 1
}
