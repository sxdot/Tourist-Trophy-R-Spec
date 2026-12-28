#!/usr/bin/env bash
# The unsigned iOS app with Xcode, compiled through ccache (.github/actions/compiler-cache). The playtest and the release
# build it the same way, so they share the cache.
set -euo pipefail
cd "$(dirname "$0")/../.."
# Xcode has no compiler launcher and starts the compiler without this shell's variables: give it a program for each
# compiler that sets them itself.
wrap="$RUNNER_TEMP/ccache-xcode"
mkdir -p "$wrap"
for name in clang clang++; do
    {
        echo '#!/bin/sh'
        for key in CCACHE_DIR CCACHE_BASEDIR CCACHE_NOHASHDIR CCACHE_COMPILERCHECK CCACHE_MAXSIZE; do
            printf "export %s='%s'\n" "$key" "${!key}"
        done
        printf "exec '%s' '%s' \"\$@\"\n" "$(command -v ccache)" "$(xcrun --sdk iphoneos --find "$name")"
    } > "$wrap/$name"
    chmod +x "$wrap/$name"
done
ccache -z
./tools/configure.sh -G Xcode -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_ARCHITECTURES=arm64 \
    -DCMAKE_OSX_DEPLOYMENT_TARGET=16.0 -DGT3R_FETCH_SDL=ON -DTT_MOVIE_AC3=OFF \
    -DCMAKE_XCODE_ATTRIBUTE_CC="$wrap/clang" -DCMAKE_XCODE_ATTRIBUTE_CXX="$wrap/clang++" \
    -DCMAKE_XCODE_ATTRIBUTE_LD="$(xcrun --sdk iphoneos --find clang)" \
    -DCMAKE_XCODE_ATTRIBUTE_LDPLUSPLUS="$(xcrun --sdk iphoneos --find clang++)" \
    -DCMAKE_XCODE_ATTRIBUTE_COMPILER_INDEX_STORE_ENABLE=NO
cmake --build build --config Release --target ttr -- -quiet
ccache -s
