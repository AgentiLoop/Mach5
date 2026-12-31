#!/usr/bin/env python3
# Makes Kernel/AppleSilicon/GpuLayout.h: how the M1's GPU firmware (of macOS 13.5) has its work laid out in memory, from m1n1's
# description of it (1.6.1, proxyclient, MIT licence, The Asahi Linux Contributors).
#   buildgpulayout.py M1N1/proxyclient > GpuLayout.h      (needs Python's construct and pyserial)
import sys
sys.path.insert(0, sys.argv[1])
from m1n1.constructutils import Ver, ConstructClassBase
if "G15" not in Ver.MATRIX["G"]: Ver.MATRIX["G"].append("G15")
Ver._version["V"] = "V13_5"; Ver._version["G"] = "G13"
from m1n1.fw.agx import cmdqueue, microsequence, channels
import construct
wanted = [cmdqueue.WorkCommandBarrier, cmdqueue.WorkCommandInitBM, cmdqueue.WorkCommand3D, cmdqueue.WorkCommandTA, cmdqueue.EventControl, cmdqueue.JobList,
          cmdqueue.GPUContextData, cmdqueue.CommandQueuePointers, cmdqueue.CommandQueueInfo, microsequence.BufferManagerInfo, microsequence.BufferManagerBlockControl,
          microsequence.BufferManagerCounter, microsequence.BufferManagerMisc, microsequence.BufferThing, microsequence.Start3DCmd, microsequence.Finalize3DCmd,
          microsequence.StartTACmd, microsequence.FinalizeTACmd, microsequence.TimestampCmd, microsequence.WaitForInterruptCmd, microsequence.EndCmd, channels.RunCmdQueueMsg]
done = []
def inner(con):
    while True:
        if isinstance(con, Ver):
            if not con._active(): return None
            con = con.subcon
        elif isinstance(con, type): return con
        elif isinstance(con, construct.Array): return con
        elif hasattr(con, "subcon") and not isinstance(con, construct.Struct): con = con.subcon
        else: return con
def size_of(con):
    try: return con.sizeof()
    except Exception: return con._sizeof(construct.Container(), "")
def declare(con, name):
    kind = inner(con); size = size_of(con)
    if isinstance(kind, construct.Array): return declare(kind.subcon, "%s[%d]" % (name, kind.count))
    if isinstance(kind, type) and issubclass(kind, ConstructClassBase):
        if isinstance(inner(kind.subcon), construct.Struct): emit(kind); return "Gpu%s %s;" % (kind.__name__, name)
        return declare(kind.subcon, name)
    if size in (1, 2, 4, 8) and isinstance(kind, construct.FormatField): return "uint%d_t %s;" % (size * 8, name)
    return "uint8_t %s[%d];" % (name, size)
def emit(cls):
    if cls in done: return
    lines, seen, spare = [], set(), 0
    for con in inner(cls.subcon).subcons:
        if inner(con) is None or size_of(con) == 0: continue
        name = con.name
        if not name or name in seen: name = "%s_%d" % (name or "pad", spare); spare += 1
        seen.add(name); lines.append("    " + declare(con, name))
    done.append(cls)
    print("typedef struct __attribute__((packed)) {\n%s\n} Gpu%s;\n_Static_assert(sizeof(Gpu%s) == %d, \"the firmware's layout\");" % ("\n".join(lines), cls.__name__, cls.__name__, cls.sizeof()))
print("// Made by Tools/buildgpulayout.py from m1n1's description of the GPU's firmware. Do not change it by hand.\n// Copyright The Asahi Linux Contributors, MIT licence (https://github.com/AsahiLinux/m1n1, 1.6.1).\n#ifndef X51_GPU_LAYOUT_H\n#define X51_GPU_LAYOUT_H\n\n#include <stdint.h>\n")
for cls in wanted: emit(cls)
print("#endif")
