#!/bin/zsh
# Native iframe loading and scheduling with real QuickJS, without network or media.
set -e
setopt extendedglob
cd ${0:A:h}/..
swift build -c release --target WebEngine
build=$(mktemp -d "${TMPDIR:-/tmp}/mach5-frame-runtime.XXXXXX")
trap 'rm -f "$build/frame-runtime"; rmdir "$build"' EXIT
clang -O2 -fsanitize=address,undefined -Wall -Wno-unused-function -Wno-unused-parameter \
    -ffunction-sections -fdata-sections -IX51/Web/include -IX51/Shared -IX51/Strata/include \
    -iquote X51/Library/include -Wl,-dead_strip Tests/frame-runtime.c \
    X51/Web/*.c~X51/Web/(Main|Fetch|Machine|GpuCard|CardHost).c \
    .build/release/QuickJS.o .build/release/OpusDecoder.o -o "$build/frame-runtime"
"$build/frame-runtime"
