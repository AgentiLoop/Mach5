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
# The desktop has the driver in use while it brings windows to the glass with it: then what is loaded is tried.
$here/remote.sh -i 'cat > /Home/gpu.driver; if driver remove gpu 2> /dev/null; then driver load /Home/gpu.driver; else echo "the driver that is loaded is tried"; fi; rm /Home/gpu.driver' < $work/gpu.driver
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
    # What programs say that draw and calculate with OpenGL: DIFF where it is not as it should be, or not as another OpenGL has it.
    for name in space compute desktop kernels; do
        Build/Arm64/cc -o $work/$name $here/Tests/Compiler/$name.c
        $here/remote.sh -i "cat > /Home/gputest && chmod 755 /Home/gputest" < $work/$name
        for turn in "" X51_NO_FACET=1; do $here/remote.sh -t 120 "$turn /Home/gputest" > $work/said$turn; done
        grep -q "VideoCore" $work/said || { echo "$name: not on the GPU"; bad=1; }
        case $name in
        desktop) python3 $here/Tests/desktop.py $here/Tests/Compiler/desktop.txt $work/said > $work/wrong || true;;
        kernels) python3 $here/Tests/kernels.py $work/saidX51_NO_FACET=1 $work/said > $work/wrong || true;;
        *) grep DIFF $work/said > $work/wrong || true;;
        esac
        [[ -s $work/wrong ]] && { bad=1; cut -c1-300 $work/wrong | head -20; }
        grep -q "$name done" $work/said && echo "$name: $(grep -c . $work/wrong || true) not right" || { echo "$name: did not come to its end"; bad=1; }
    done
    # Facet3D, which only knows the GPU.
    Build/Arm64/cc -o $work/facet3d $here/Tests/Compiler/facet3d.c
    $here/remote.sh -i "cat > /Home/gputest && chmod 755 /Home/gputest" < $work/facet3d
    $here/remote.sh -t 120 /Home/gputest > $work/said
    if grep "DIFF\|no GPU" $work/said || ! grep -q "facet3d done" $work/said; then bad=1; echo "facet3d: not right"; else echo "facet3d: 0 not right"; fi
    for seed in {1..5}; do python3 $here/Tests/gpu-random.py $seed > $work/random; try "random $seed" $work/random; done
fi
exit $bad
