#!/bin/zsh
# Production native fetch reader, with local framed bytes and sanitizer checks.
set -e
cd ${0:A:h}/..
build=$(mktemp -d "${TMPDIR:-/tmp}/mach5-fetch-load.XXXXXX")
trap 'rm -f "$build/fetch-load"; rmdir "$build"' EXIT
clang -O2 -fsanitize=address,undefined -Wall -Wno-unused-function -Wno-unused-parameter \
    -ffunction-sections -fdata-sections -IX51/Web/include -IX51/Shared -IX51/Strata/include \
    -iquote X51/Library/include -Wl,-dead_strip Tests/fetch-load.c X51/Web/Text.c -o "$build/fetch-load"
"$build/fetch-load"
