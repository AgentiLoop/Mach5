#!/usr/bin/env python3
# Makes Kernel/AppleSilicon/GpuStart.h: what the M1's GPU firmware (of macOS 13.5) is given at its start.
#   buildgpustart.py CAPTURE.json CAPTURE.bin DEVICE-TREE.bin > GpuStart.h
# The capture is of what m1n1 1.6.1's description of the firmware (proxyclient/m1n1/agx, MIT licence, The Asahi Linux
# Contributors) made for one Mac mini. Its device tree is only looked at for the table of clocks and voltages it was made with.
import json, struct, sys
start = json.load(open(sys.argv[1])); data = open(sys.argv[2], "rb").read(); tree = open(sys.argv[3], "rb").read()
def property_of(name):
    at = tree.index(b"gpu,t8103"); found = []
    place = tree.find(name.encode() + b"\0")
    while place >= 0:
        found.append(place); place = tree.find(name.encode() + b"\0", place + 1)
    place = min(found, key=lambda where: abs(where - at))
    length = struct.unpack_from("<I", tree, place + 32)[0] & 0x7FFFFFFF
    return tree[place + 36:place + 36 + length]
def bits(flags):
    shifts = dict(OS=55, UXN=54, PXN=53, nG=11, AF=10, SH=8, AP=6, AttrIndex=2, TYPE=1, VALID=0)
    all_flags = dict(OS=1, AttrIndex=0, VALID=1, TYPE=1, AP=1, AF=1, UXN=1); all_flags.update(flags)
    return sum(value << shifts[name] for name, value in all_flags.items())
blocks, maps = {}, []
for context, seen, physical, size, flags in start["maps"]:
    assert context == 0
    size = (size + 0x3FFF) & ~0x3FFF
    if physical < 0x300000000: maps.append((seen, size, bits(flags), physical)); continue
    block = blocks.setdefault(physical, len(blocks))
    maps.append((seen, size, bits(flags), block))
runs = []
for one in start["objects"]:
    content = data[one["at"]:one["at"] + one["size"]]; at = 0
    while at < len(content):
        if not content[at]: at += 1; continue
        end = last = at
        while end < len(content) and end - last < 12:
            if content[end]: last = end
            end += 1
        runs.append((one["va"] + at, content[at:last + 1])); at = last + 1
named = {one["name"]: one["va"] for one in start["objects"]}
print("// Made by Tools/buildgpustart.py from m1n1's description of the GPU's firmware. Do not change it by hand.\n// Copyright The Asahi Linux Contributors, MIT licence (https://github.com/AsahiLinux/m1n1, 1.6.1).")
print("#define GPU_START_BLOCKS %du" % len(blocks))
print("#define GPU_START_DATA 0x%X" % start["initdata"])
for name, key in (("COMMANDS", "Channel.DevCtrl"), ("EVENTS", "Channel.Event"), ("LOG", "Channel.FWLog"), ("TRACE", "Channel.KTrace"), ("COUNTS", "Channel.Stats"), ("SHAPES", "Channel.TA_1"), ("PIXELS", "Channel.3D_1")):
    print("#define GPU_%s_RING 0x%X\n#define GPU_%s_STATE 0x%X" % (name, named[key + ".ring"], name, named[key + ".state"]))
for name, key, offset in (("SHAPES", "InitData_GPUGlobalStatsTA", 4), ("PIXELS", "InitData_GPUGlobalStats3D", 8)): print("#define GPU_%s_STATISTICS 0x%X" % (name, named[key] + offset))
print("#define GPU_FIRMWARE_STATUS 0x%X" % named["InitData_FWStatus"])
print("// Where the firmware sees it, how long it is, the entry's bits, and which block of memory, or which registers, it is.")
print("static const struct { uint64_t seen; uint32_t byteCount; uint64_t bits, what; } gpuStartMaps[] = {")
for one in maps: print("    { 0x%X, 0x%X, 0x%X, 0x%X }," % one)
print("};\n// The clocks and voltages it was made with, as the device tree has them.\nstatic const uint32_t gpuStartClocks[] = {")
clocks = property_of("perf-states"); print("    " + ", ".join("0x%X" % word for word in struct.unpack("<%dI" % (len(clocks) // 4), clocks)))
print("};\n// What is not 0 of the memory: an address of 8 bytes, a length of 2, and so many bytes.\nstatic const uint8_t gpuStartBytes[] = {")
stream = b"".join(struct.pack("<QH", address, len(content)) + content for address, content in runs)
for at in range(0, len(stream), 24): print("    " + ", ".join(str(byte) for byte in stream[at:at + 24]) + ",")
print("};")
