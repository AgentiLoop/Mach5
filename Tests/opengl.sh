#!/bin/zsh
# Desktop OpenGL: Tests/opengl.sh make lets Apple's OpenGL on this Mac write Tests/Compiler/desktop.txt, which X51 is compared
# with; Tests/opengl.sh compare FILE says how what a program of X51 said is different. No line: it is not.
set -euo pipefail
here=${0:A:h}
if [[ ${1:-} = make ]]; then
    work=$(mktemp -d); trap 'rm -rf $work' EXIT
    clang -w -DUSES_APPLE -DGL_SILENCE_DEPRECATION -o $work/desktop $here/Compiler/desktop.c -framework OpenGL
    $work/desktop > $here/Compiler/desktop.txt
    grep -c . $here/Compiler/desktop.txt
else exec python3 $here/desktop.py $here/Compiler/desktop.txt $2; fi
