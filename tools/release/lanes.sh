#!/usr/bin/env bash
# Package metadata and framework paths for each release lane.
# shellcheck disable=SC2034
HOOKKIT_PACKAGE=me.jjolano.fmwk.hookkit
HOOKKIT_GUM_PACKAGE=$HOOKKIT_PACKAGE.gum

hookkit_lanes() {
    echo "rootful-legacy rootful-modern rootless roothide"
}

# Sets lane_* variables; callers localize the fields they consume.
# shellcheck disable=SC2034
hookkit_lane() {
    lane_package=$HOOKKIT_PACKAGE
    lane_name='HookKit Framework'
    lane_conflicts=", $HOOKKIT_PACKAGE.legacy"
    lane_provides=
    lane_ceiling=
    lane_payload=Library/Frameworks/HookKit.framework
    lane_destination=iphone/$1/HookKit.framework
    lane_install_name='@rpath/HookKit.framework/HookKit'
    case "$1" in
        rootful-legacy)
            lane_package=$HOOKKIT_PACKAGE.legacy
            lane_name='HookKit Framework (Legacy)'
            lane_conflicts=", $HOOKKIT_PACKAGE"
            lane_provides=$lane_conflicts
            lane_arch=iphoneos-arm
            lane_floor=9.0
            lane_ceiling=14.0
            ;;
        rootful-modern)
            lane_arch=iphoneos-arm
            lane_floor=14.0
            lane_destination=HookKit.framework
            ;;
        rootless)
            lane_arch=iphoneos-arm64
            lane_floor=15.0
            lane_payload=var/jb/$lane_payload
            ;;
        roothide)
            lane_arch=iphoneos-arm64e
            lane_floor=15.0
            lane_install_name='@loader_path/.jbroot/Library/Frameworks/HookKit.framework/HookKit'
            ;;
        *) return 1 ;;
    esac
}
