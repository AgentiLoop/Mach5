#!/bin/zsh
# Is a script's result the same with the JIT (X51/Web/Jit) as without? On this Mac, for an Apple processor:
#   Tests/jit.sh [COUNT]    COUNT random programs (2000) with every function translated at once, and memory checked
#   Tests/jit.sh speed      how much faster it is
# QUICKJS=FOLDER in front tries another version of QuickJS, before it is copied to X51/Web/QuickJS.
# A new QuickJS is learned by X51/Tools/learnjit.py, which uses the same programs; this is for more of them, and other ones.
set -e
cd ${0:A:h}/..
web=$PWD/X51/Web build=$PWD/.build/jit
quickjs=${QUICKJS:-$web/QuickJS}
mkdir -p $build && rm -f $build/wrong-*(N)
python3 X51/Tools/addjit.py $quickjs $build
flags=(-w -DNDEBUG -D_GNU_SOURCE -fwrapv -funsigned-char -I$quickjs -I$web/Jit -I$build)
make_one() { local name=$1 source=$2; shift 2; clang $flags $@ $source $quickjs/{libregexp,libunicode,dtoa}.c Tests/Jit/run.c -o $build/$name; }
make_one plain $quickjs/quickjs.c -O2 &
if [[ $1 == speed ]]; then
    make_one jit $build/quickjs.c -O2
    wait
    for turn in 1 2 3; do for kind in plain jit; do $build/$kind Tests/Jit/speed.js | sed "s/^/$kind /"; done; done |
        awk '$2 != "left:" { if (!(($1, $2) in least) || $3 < least[$1, $2]) least[$1, $2] = $3; if (!($2 in seen)) { seen[$2] = 1; order[++count] = $2 } }
             END { print "              plain     JIT"; for (i = 1; i <= count; i++) printf "%-10s %7.1f %7.1f  %5.2f times as fast\n", order[i], least["plain", order[i]], least["jit", order[i]], least["plain", order[i]] / least["jit", order[i]] }'
    exit
fi
make_one jit $build/quickjs.c -O1 -g -fsanitize=address -DJIT_HOT=2 -DJIT_SHORT=0 &
make_one reusing $build/quickjs.c -O1 -DJIT_HOT=2 -DJIT_SHORT=0        # memory checked, it does not use objects again
wait
export ASAN_OPTIONS=detect_leaks=0:allocator_may_return_null=1
$build/plain Tests/Jit/each.js | grep -v "^left:" > Tests/Jit/each.expected        # for what runs it in X51 (WebEngineTests)
cmp <($build/plain Tests/Jit/each.js) <($build/jit Tests/Jit/each.js) && echo "every instruction with every kind of value: the same"
cmp <($build/plain Tests/Jit/clock.js) <($build/jit Tests/Jit/clock.js) && echo "functions with none below them: the same"
cmp <($build/plain Tests/Jit/accessors.js) <($build/jit Tests/Jit/accessors.js) && echo "getters, setters, conditions, arrays that grow, split and join: the same"
for script in each accessors clock frames; do cmp <($build/plain Tests/Jit/$script.js | grep -v "^left:") <($build/reusing Tests/Jit/$script.js | grep -v "^left:"); done && echo "with objects used again: the same"
cmp <(MEGABYTES=48 $build/plain Tests/Jit/limit.js) <(MEGABYTES=48 $build/reusing Tests/Jit/limit.js) && echo "with little memory: the same"
number=${1:-2000} first=$((RANDOM * 100000)) failed=0 pids=()
for worker in 0 1 2 3 4 5; do
    python3 Tests/Jit/fuzz.py $build $((first + worker * 10000)) $((number / 6 + 1)) &
    pids+=($!)
done
for pid in $pids; do wait $pid || failed=1; done
python3 Tests/Jit/sh4.py $build $first $((number / 20 + 6)) || failed=1       # a game's processor, which has a way of its own (Sh4.h)
exit $failed
