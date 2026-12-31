#!/bin/zsh
# Makes Kernel/AppleSilicon/ChipDraw.h with Tools/buildchipdraw.c.
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d); trap "rm -rf $work" EXIT
printf '#include <stdint.h>\nenum X51ShareKind { X51ShareMain };\nvoid *x51CreateShare(uint32_t byteCount, enum X51ShareKind kind, uint32_t *share);\nint x51UnmapShare(void *memory);\n' > $work/X51.h
clang -std=gnu11 -O1 -w -fsanitize=address,undefined -Wl,-dead_strip -I$work -IWeb -IWeb/include -IShared -o $work/tool Tools/buildchipdraw.c Web/AgxCode.c Web/AgxList.c Web/AgxTexture.c Web/GpuTexture.c Web/Gl.c Web/Shader.c Web/ShaderRun.c Web/Text.c
$work/tool > $work/ChipDraw.h
mv $work/ChipDraw.h Kernel/AppleSilicon/ChipDraw.h
