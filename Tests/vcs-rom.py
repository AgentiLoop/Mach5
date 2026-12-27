#!/usr/bin/env python3
"""Generate an original, silent 4 KB raster/input fixture; not a downloaded game."""
import pathlib
import sys

code = bytearray()
labels = {}
branches = []


def emit(*values):
    code.extend(values)


def label(name):
    labels[name] = len(code)


def branch(opcode, name):
    emit(opcode, 0)
    branches.append((len(code) - 1, name))


emit(0x78, 0xD8, 0xA2, 0xFF, 0x9A)  # SEI, CLD, LDX #$FF, TXS
emit(0xA9, 0, 0xA2, 0x7F)
label("clear")
emit(0x95, 0, 0xCA)  # Clear TIA, no audio sequence or asset.
branch(0x10, "clear")
label("frame")
emit(0xA9, 2, 0x85, 1, 0x85, 0)  # VBLANK and VSYNC on
emit(0xA2, 3)
label("sync")
emit(0x85, 2, 0xCA)
branch(0xD0, "sync")
emit(0xA9, 0, 0x85, 0, 0xA2, 37)
label("blank")
emit(0x85, 2, 0xCA)
branch(0xD0, "blank")
emit(0x85, 1, 0xA2, 192)  # End VBLANK.
label("visible")
emit(0x85, 2, 0x8A, 0x4D, 0x80, 2, 0x85, 9, 0xCA)  # Color = row XOR joystick.
branch(0xD0, "visible")
emit(0xA9, 2, 0x85, 1, 0xA2, 30)
label("overscan")
emit(0x85, 2, 0xCA)
branch(0xD0, "overscan")
address = 0xF000 + labels["frame"]
emit(0x4C, address & 255, address >> 8)
for offset, target in branches:
    distance = labels[target] - offset - 1
    assert -128 <= distance <= 127
    code[offset] = distance & 255
assert len(code) <= 4090
code.extend(bytes(4090 - len(code)))
code.extend(bytes((0, 0xF0)) * 3)
path = pathlib.Path(sys.argv[1])
path.write_bytes(code)
print(f"Wrote original silent raster fixture: {path} ({len(code)} bytes)")
