#!/bin/bash
# Cross-compiles the Windows x64 executables on macOS.
#
# Mirrors native/build.ps1: same sources, compiler flags and link flags, only
# the host toolchain differs. Keep both scripts in step. A successful build
# proves compilation only; the self-test, UI and rendering checks need Windows.
#
# Usage: native/build-mac.sh [--debug] [--dev-tools] [--output-dir <dir>]
#                            [--test-version <x.y.z>]
#   --dev-tools builds RenderMesh-dev.exe (adds -DRM_DEV_TOOLS).
#   --test-version overrides the program version, for tests of the LAN update.
set -euo pipefail

native_root="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)"
repo_root="$(dirname "$native_root")"
configuration=Release
dev_tools=0
output_dir=""
test_version=""

while [ $# -gt 0 ]; do
    case "$1" in
        --debug) configuration=Debug ;;
        --dev-tools) dev_tools=1 ;;
        --output-dir)
            [ $# -ge 2 ] || { echo "--output-dir needs a value." >&2; exit 2; }
            output_dir="$2"; shift ;;
        --test-version)
            [ $# -ge 2 ] || { echo "--test-version needs a value." >&2; exit 2; }
            test_version="$2"; shift ;;
        -h|--help) sed -n '2,12s/^# \{0,1\}//p' "${BASH_SOURCE[0]}"; exit 0 ;;
        *) echo "Unknown option: $1" >&2; exit 2 ;;
    esac
    shift
done

toolchain="$(find "$repo_root/tools" -maxdepth 1 -type d \
    -name 'llvm-mingw-*-ucrt-macos-universal' 2>/dev/null | sort -r | head -n 1)"
if [ -z "$toolchain" ]; then
    echo "llvm-mingw macOS toolchain not found under tools/." >&2
    echo "Download llvm-mingw-20260616-ucrt-macos-universal.tar.xz from" >&2
    echo "https://github.com/mstorsjo/llvm-mingw/releases/tag/20260616 and extract it there." >&2
    exit 1
fi
compiler="$toolchain/bin/x86_64-w64-mingw32-clang++"
resource_compiler="$toolchain/bin/x86_64-w64-mingw32-windres"

build_dir="${output_dir:-$native_root/build/$configuration}"
case "$build_dir" in /*) ;; *) build_dir="$PWD/$build_dir" ;; esac
case "$build_dir/" in
    */../*) echo "Build output path must not contain '..'." >&2; exit 1 ;;
    "$repo_root"/?*) ;;
    *) echo "Build output must stay inside the repository." >&2; exit 1 ;;
esac
mkdir -p "$build_dir"

name=RenderMesh
[ "$dev_tools" = 0 ] || name=RenderMesh-dev
output="$build_dir/$name.exe"
# Intermediates are named per variant so both variants can build in parallel.
resource="$build_dir/$name.mac.res.o"
# RenderMesh.rc names the icon with Windows separators. Compile a copy that only
# differs in that path; -I keeps the manifest and assets resolving from native/.
resource_script="$build_dir/$name.mac.rc"
sed '/ ICON /s#\\\\#/#g' "$native_root/RenderMesh.rc" > "$resource_script"
"$resource_compiler" --codepage=65001 -I "$native_root" "$resource_script" \
    -O coff -o "$resource"

common=(
    -std=c++20 -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00
    -Inative/src -Inative/third_party -Wall -Wextra -Wpedantic
    -Wno-language-extension-token
)
[ "$dev_tools" = 0 ] || common+=(-DRM_DEV_TOOLS)
[ -z "$test_version" ] || common+=("-DRM_APP_VERSION=\"$test_version\"")
link=(
    -municode -mwindows -static -static-libgcc -static-libstdc++
    -Wl,--gc-sections -Wl,--subsystem,windows -o "$output"
    -lws2_32 -liphlpapi -lcomctl32 -lcomdlg32 -lshell32 -lole32 -lbcrypt
    -ladvapi32 -ldxgi -ld2d1 -ldwrite -lwindowscodecs -luxtheme -lwinhttp
)
if [ "$configuration" = Release ]; then
    common+=(-Os -DNDEBUG -flto -ffunction-sections -fdata-sections)
    link+=(-Wl,--icf=safe -s)
else
    common+=(-O0 -g)
fi

cd "$repo_root"
LC_ALL=C
sources=("$native_root"/src/*.cpp)
"$compiler" "${common[@]}" "${sources[@]}" "$resource" "${link[@]}"

ls -l "$output"
shasum -a 256 "$output"
