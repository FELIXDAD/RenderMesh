#!/bin/bash
# Builds RenderMesh.app for Apple silicon on macOS.
#
# Usage: native/mac/build.sh [--debug] [--dev-tools] [--no-sign] [--dist]
#   --dev-tools  adds the built-in self-tests (RenderMesh --self-test)
#   --dist       also writes dist/<version>/RenderMesh.dmg
#
# Needs the Xcode Command Line Tools with a macOS 26 or 27 SDK. The program is
# signed ad hoc unless RENDERMESH_SIGN_IDENTITY names a certificate.
# (native/build-mac.sh is a different script: it builds the Windows EXE on a Mac.)
set -euo pipefail

native="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd -P)"
repository="$(dirname "$native")"
configuration=Release
developer=0
dist=0
sign=1
for option in "$@"; do
    case "$option" in
        --debug) configuration=Debug ;;
        --dev-tools) developer=1 ;;
        --dist) dist=1 ;;
        --no-sign) sign=0 ;;
        -h|--help) sed -n '2,11s/^# \{0,1\}//p' "${BASH_SOURCE[0]}"; exit 0 ;;
        *) echo "Unknown option: $option" >&2; exit 2 ;;
    esac
done
if [ "$dist" = 1 ] && { [ "$developer" = 1 ] || [ "$configuration" = Debug ]; }; then
    echo "--dist packages the release build only." >&2
    exit 2
fi

version="$(sed -n 's/^#define RM_APP_VERSION "\(.*\)"$/\1/p' "$native/src/Core.hpp")"
[ -n "$version" ] || { echo "Application version not found in Core.hpp." >&2; exit 1; }

cd "$native"
jobs=$(( $(sysctl -n hw.ncpu) / 2 ))
make -f mac/Makefile -j"$jobs" CONFIG="$configuration" DEV="$developer"

output="build/mac/$configuration"
[ "$developer" = 0 ] || output="$output-dev"
application="$output/RenderMesh.app"
rm -rf "$application"
mkdir -p "$application/Contents/MacOS" "$application/Contents/Resources"
cp "$output/RenderMesh" "$application/Contents/MacOS/RenderMesh"
[ "$configuration" = Debug ] || strip -x "$application/Contents/MacOS/RenderMesh"
sed "s/@VERSION@/$version/g" mac/Info.plist > "$application/Contents/Info.plist"
plutil -lint -s "$application/Contents/Info.plist"
printf 'APPL????' > "$application/Contents/PkgInfo"
cp "$repository/LICENSE" "$repository/THIRD_PARTY_NOTICES.md" "$application/Contents/Resources/"

# The icon keeps the margin that macOS expects around the rounded square.
icon="$output/RenderMesh.icns"
if [ ! -f "$icon" ] || [ assets/RenderMesh-icon.png -nt "$icon" ]; then
    set="$output/RenderMesh.iconset"
    rm -rf "$set"
    mkdir -p "$set"
    base="$output/icon-1024.png"
    sips -z 824 824 assets/RenderMesh-icon.png --out "$base" >/dev/null
    sips -p 1024 1024 "$base" >/dev/null
    for size in 16 32 128 256 512; do
        sips -z $size $size "$base" --out "$set/icon_${size}x${size}.png" >/dev/null
        sips -z $((size * 2)) $((size * 2)) "$base" --out "$set/icon_${size}x${size}@2x.png" >/dev/null
    done
    iconutil -c icns "$set" -o "$icon"
fi
cp "$icon" "$application/Contents/Resources/RenderMesh.icns"

if [ "$sign" = 1 ]; then
    identity="${RENDERMESH_SIGN_IDENTITY:--}"
    options=(--force --sign "$identity")
    # Hardened runtime and a timestamp are required for notarization.
    [ "$identity" = "-" ] || options+=(--options runtime --timestamp)
    codesign "${options[@]}" "$application"
    codesign --verify --strict "$application"
fi
echo "native/$application ($version)"

if [ "$dist" = 1 ]; then
    # The name has no version, so the download address never changes.
    mkdir -p "$repository/dist/$version"
    image="$repository/dist/$version/RenderMesh.dmg"
    stage="$(mktemp -d)"
    chmod 755 "$stage"
    trap 'rm -rf "$stage"' EXIT
    ditto "$application" "$stage/RenderMesh.app"
    ln -s /Applications "$stage/Applications"
    cp "$repository/QUICKSTART-macOS-zh-CN.txt" "$stage/使用说明.txt"
    rm -f "$image"
    hdiutil create -quiet -volname RenderMesh -srcfolder "$stage" -fs HFS+ -format UDZO "$image"
    echo "dist/$version/$(basename "$image")"
    shasum -a 256 "$image" | awk '{print "SHA-256 " $1}'
fi
