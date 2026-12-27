#!/bin/zsh
# Is WebAssembly the same as machine code (X51/Web/WasmCode.h) as by the interpreter? On this Mac, for an Apple processor:
#   Tests/wasm.sh [COUNT]   the official tests, and COUNT random programs (600), with functions translated at once or later
#   Tests/wasm.sh speed     how much faster it is
# Needs wast2json (brew install wabt), and the first time the network: github.com/WebAssembly/testsuite, as it was for version 2.
set -e
cd ${0:A:h}/..
build=$PWD/.build/wasm suite=$PWD/.build/wasm-testsuite
mkdir -p $build/spec $build/random
[[ -d $suite ]] || { git clone -q https://github.com/WebAssembly/testsuite $suite; git -C $suite checkout -q 7ef86dd; }
for file in $suite/*.wast; do [[ ${file:t} == simd_* || -f $build/spec/${file:t:r}.json ]] || wast2json $file -o $build/spec/${file:t:r}.json; done
awk '/^if \(native.wasm\)/ { on = 1 } /^const WebAssembly = window/ { on = 0 } on' X51/Web/Page.js | cat Tests/Wasm/prelude.js - > $build/page.js
for name in quickjs libregexp libunicode dtoa; do
    [[ $build/$name.o -nt X51/Web/QuickJS/$name.c ]] || clang -w -O2 -fwrapv -funsigned-char -DNDEBUG -D_GNU_SOURCE -c X51/Web/QuickJS/$name.c -o $build/$name.o &
done
wait
make_one() { local name=$1; shift; clang -Wall -Wno-unused-parameter -Wno-unused-function -IX51/Web -IX51/Web/include -D_GNU_SOURCE $@ X51/Web/Wasm.c Tests/Wasm/run.c $build/{quickjs,libregexp,libunicode,dtoa}.o -o $build/$name; }
wat2wasm Tests/Wasm/speed.wat -o $build/speed.wasm
make_one plain -O2 -DWASM_HOT=2000000000 &
make_one fast -O2 &
if [[ $1 == speed ]]; then
    wait
    for kind in plain fast; do $build/$kind $build/page.js Tests/Wasm/speed.js | sed "s/^/$kind /"; done |
        awk '{ if ($1 == "plain") { order[++count] = $2; plain[$2] = $3 } else fast[$2] = $3 } END { for (i = 1; i <= count; i++) printf "%-10s %8.1f %7.1f  %5.1f times as fast\n", order[i], plain[order[i]], fast[order[i]], plain[order[i]] / fast[order[i]] }'
    exit
fi
for hot in 1 2 5; do make_one hot$hot -O1 -g -fsanitize=address,undefined -fno-sanitize=alignment -DWASM_HOT=$hot & done
wait
export ASAN_OPTIONS=detect_leaks=0:allocator_may_return_null=1
$build/plain $build/page.js Tests/Wasm/spec.js $build/spec/*.json > $build/spec.plain
for hot in hot1 hot2 hot5 fast; do $build/$hot $build/page.js Tests/Wasm/spec.js $build/spec/*.json | cmp - $build/spec.plain; done
echo "official tests: $(tail -1 $build/spec.plain), all of them the same as machine code"
python3 Tests/Wasm/fuzz.py $build $((RANDOM * 100000)) ${1:-600}
