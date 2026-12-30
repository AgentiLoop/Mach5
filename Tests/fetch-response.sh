#!/bin/zsh
# Page.js fetch/Response integration, using local bytes and no network/media.
set -e
setopt extendedglob
cd ${0:A:h}/..
make -C X51 Web/PageScript.h
swift build -c release --target WebEngine
build=$(mktemp -d "${TMPDIR:-/tmp}/mach5-fetch-response.XXXXXX")
trap 'rm -f "$build/fetch-response"; rmdir "$build"' EXIT
clang -O2 -Wall -Wno-unused-parameter -IX51/Web/include -IX51/Shared \
    Tests/fetch-response.c X51/Web/*.c~X51/Web/(Script|Main|Fetch|Machine|GpuCard|CardHost).c \
    .build/release/QuickJS.o .build/release/OpusDecoder.o -o "$build/fetch-response"
"$build/fetch-response"
