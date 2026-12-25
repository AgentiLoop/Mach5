#!/bin/zsh
# Whether the Raspberry Pi 5's GPU gives with the shaders of X51/Web/GpuCode.c what the processor gives. For a Pi that
# runs X51 in this network (see remote.sh):
#   Tests/gpu.sh            the usual programs, and some random ones
#   Tests/gpu.sh FILE...    whole shaders for pixels, such as those Three.js makes
set -euo pipefail
here=${0:A:h:h} work=$(mktemp -d)
trap 'rm -rf $work' EXIT
cd $here/X51
printf '#include <stdint.h>\nenum X51ShareKind { X51ShareMain };\nvoid *x51CreateShare(uint32_t byteCount, enum X51ShareKind kind, uint32_t *share);\nint x51UnmapShare(void *memory);\n' > $work/X51.h
clang -std=gnu11 -O1 -g -w -fsanitize=address,undefined -Wl,-dead_strip -I$work -I. -IWeb -IWeb/include -IShared -o $work/memory \
    ../Tests/gpu-memory.c Web/GpuCode.c Web/GpuTexture.c Web/Gl.c Web/Shader.c Web/ShaderRun.c Web/Text.c
$work/memory 1 && $work/memory 2 refuse
clang -std=gnu11 -O1 -g -fsanitize=address,undefined -Wl,-dead_strip -IWeb -IWeb/include -IShared -o $work/gpushaders \
    Tools/gpushaders.c Web/GpuCode.c Web/GpuTexture.c Web/Gl.c Web/Shader.c Web/ShaderRun.c Web/Text.c
Build/Arm64/cc -driver -o $work/gpu.driver Gpu/gpu.c
$here/remote.sh -i 'driver remove gpu > /dev/null; cat > /Home/gpu.driver && driver load /Home/gpu.driver' < $work/gpu.driver
bad=0
try() { # what, and a file of shaders or nothing
    $work/gpushaders make $work/job ${2:+$2} > /dev/null
    $here/remote.sh -i 'cat > /dev/gpujob && cat /dev/gpujob' < $work/job > $work/result
    $work/gpushaders check $work/result ${2:+$2} > $work/said || bad=1
    grep -A1 '^WRONG\|^NOT' $work/said | cut -c1-300 || true
    echo "$1: $(tail -1 $work/said)"
}
if [[ $# -gt 0 ]]; then
    printf '@%s\n' ${@:A} > $work/files
    try "these" $work/files
else
    try "usual"
    try "large" $here/Tests/gpu-large.txt
    for seed in {1..5}; do python3 $here/Tests/gpu-random.py $seed > $work/random; try "random $seed" $work/random; done
fi
exit $bad
