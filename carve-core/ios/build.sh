#!/bin/bash
# Builds Carve Core Probe and runs it.
#
#   ios/build.sh device [UDID]   the connected iPad (the first one, without UDID)
#   ios/build.sh sim [UDID]      a booted or bootable iPad simulator
#   ... -- --autoplay all-demo --buffer 64 --stress --seconds 20
#                                play without tapping and print status (see main.m)
#
#   TEAM=...        signing team for the device build (default: carve-daw's)
#   BUILD_DIR=...   where the Xcode project goes (default: target/ios-<kind>)
set -euo pipefail

kind="${1:?usage: build.sh device|sim [UDID] [-- app arguments]}"
shift
udid=""
if [ $# -gt 0 ] && [ "$1" != "--" ]; then udid="$1"; shift; fi
[ "${1:-}" = "--" ] && shift
# Anything after --: launch arguments, e.g. -- --autoplay all-demo --buffer 64 --seconds 20.
# With arguments the device launch waits and shows the app's output.
here="$(cd "$(dirname "$0")" && pwd)"
crate="$(cd "$here/.." && pwd)"
team="${TEAM:-5WLLZHK49R}"
build="${BUILD_DIR:-$crate/target/ios-$kind}"
bundle_id=com.hashrock.carve-core-probe

case "$kind" in
    device) target=aarch64-apple-ios;     sdk=iphoneos ;;
    sim)    target=aarch64-apple-ios-sim; sdk=iphonesimulator ;;
    *) echo "device or sim" >&2; exit 2 ;;
esac

(cd "$crate" && cargo build --release --lib --target "$target")
lib="$crate/target/$target/release/libcarve_core.a"

cmake -S "$here" -B "$build" -G Xcode \
    -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_SYSROOT="$sdk" -DCMAKE_OSX_ARCHITECTURES=arm64 \
    -DCMAKE_XCODE_ATTRIBUTE_DEVELOPMENT_TEAM="$team" -DCMAKE_XCODE_ATTRIBUTE_CODE_SIGN_STYLE=Automatic \
    -DCARVE_CORE_LIB="$lib" > "$build.cmake.log"

cmake --build "$build" --config Release -- -sdk "$sdk" -allowProvisioningUpdates -quiet
app="$build/Release-$sdk/CarveCoreProbe.app"
[ -d "$app" ] || app="$(find "$build" -name CarveCoreProbe.app -path "*Release*" | head -1)"
echo "built: $app"

if [ "$kind" = device ]; then
    if [ -z "$udid" ]; then
        udid="$(xcrun devicectl list devices 2>/dev/null | awk '/connected/ && /iPad/ { for (i = 1; i <= NF; i++) if ($i ~ /^[0-9A-F]{8}-[0-9A-F]{16}$/) { print $i; exit } }')"
    fi
    [ -n "$udid" ] || { echo "no connected iPad" >&2; exit 1; }
    xcrun devicectl device install app --device "$udid" "$app" > /dev/null
    if [ $# -gt 0 ]; then
        xcrun devicectl device process launch --terminate-existing --console --device "$udid" "$bundle_id" "$@"
    else
        xcrun devicectl device process launch --terminate-existing --device "$udid" "$bundle_id"
    fi
else
    if [ -z "$udid" ]; then
        udid="$(xcrun simctl list devices available | grep 'iPad Pro 13-inch' | grep -oE '[0-9A-F]{8}-([0-9A-F]{4}-){3}[0-9A-F]{12}' | head -1)"
    fi
    xcrun simctl boot "$udid" 2>/dev/null || true
    xcrun simctl install "$udid" "$app"
    xcrun simctl launch --console --terminate-running-process "$udid" "$bundle_id" "$@"
fi
