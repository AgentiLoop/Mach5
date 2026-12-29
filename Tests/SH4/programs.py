#!/usr/bin/env python3
"""Random programs for the SH-4: does X51/SH4 do what QEMU's does? programs.py FOLDER FIRST COUNT
FOLDER has `run` (run.c with X51/SH4). Every seed is some hundred programs in one image, which a small system of its own starts one
after the other; what a program leaves in the registers and in its memory is kept, and compared. QEMU is only run, as somebody
else's opinion; where it is known to differ from Renesas's manual the difference is not counted (see `known`), or such an instruction
is not among them: FMOV of pairs to and from memory, whose halves it changes round, ROTL and ROTR, whose T is always 0, STC SR, which lacks M and Q, LDC SR after a branch, and MAC.L with S,
which takes MACH's upper half for a part of the sum. Tests/SH4/cases.c
has those. FPSCR's bits for inexact and underflow are told by it in other cases than by the manual."""
import concurrent.futures
import os
import random
import struct
import subprocess
import sys

PROGRAMS, SLOT, WINDOW, RECORD = 400, 512, 256, 80 * 4
SYSTEM, INPUTS, OUTPUTS, DATA, CODE = 0, 0x10000, 0x40000, 0x80000, 0x100000
BASE = 0x8C000000
NAMES = (["r%d" % n for n in range(8, 16)] + ["low%d" % n for n in range(8)] + ["other%d" % n for n in range(2, 8)] +
         ["ssr", "spc", "sgr", "gbr", "dbr", "mach", "macl", "pr", "fpul", "fpscr", "expevt", "tra", "tea"] +
         ["f%d" % n for n in range(16)] + ["x%d" % n for n in range(16)])
SPECIAL = [0, 0x80000000, 0x3F800000, 0xBF800000, 0x7F800000, 0xFF800000, 0x7FBFFFFF, 0x7FC00000, 0x7F800001, 1, 0x807FFFFF, 0x00800000, 0x7F7FFFFF, 0x4F000000, 0xCF000000,
           0x4EFFFFFF, 0x3F000000, 0x00FFF000, 0x3F000800, 0x7FF00000, 0x7FF80000, 0xFFF00000, 0x7FF7FFFF, 0xFFFFFFFF, 0x000FFFFF, 0x00100000, 0x41E00000, 0xC1E00000, 0x3FF00000]


class Code:
    def __init__(self, at):
        self.at, self.words, self.literals = at, [], []

    def add(self, *words): self.words += words

    def literal(self, register, value):  # mov.l @(…,PC), register
        self.literals.append((len(self.words), value))
        self.words.append(0xD000 | register << 8)

    def bytes(self, size, filler=0xC3FF):
        room = size // 2 - len(self.literals) * 2
        assert len(self.words) <= room, (len(self.words), room)
        words = self.words + [filler] * (room - len(self.words))
        for index, (place, value) in enumerate(self.literals):
            distance = (self.at + (room + index * 2) * 2 - ((self.at + place * 2) & ~3) - 4) // 4
            assert 0 <= distance < 256
            words[place] |= distance
            words += [value & 0xFFFF, value >> 16]
        return struct.pack("<%dH" % len(words), *words)


def build(seed):
    chance = random.Random(seed)
    image = bytearray(CODE + (PROGRAMS + 1) * SLOT)

    def put(place, data): image[place:place + len(data)] = data

    start = Code(BASE)
    start.literal(1, BASE); start.add(0x412E)
    start.literal(1, 0x400000F0); start.add(0x410E, 0xC300)
    put(0, start.bytes(0x100))

    # The exceptions' place. Of bank 1 r0 and r1 are this one's own; everything else is kept as it was, and then set for the next program.
    code = Code(BASE + 0x100)
    add = code.add
    add(0x0002)                                         # stc sr, r0
    code.literal(1, 0xFFFF7FFF); add(0x2019 | 0 << 8)    # and r1, r0
    add(0x400E)                                         # ldc r0, sr: floats may be used
    code.literal(1, BASE + 0xF00); add(0x6012)          # mov.l @r1, r0: where the record is
    order = []                                          # from the record's start up; stored by going up
    def keep(*words): add(*words)
    for n in range(8, 16): keep(0x2002 | n << 4, 0x7004)                # mov.l rn, @r0; add #4, r0
    for n in range(8): keep(0x0182 | n << 4, 0x2012, 0x7004)            # stc rn_bank, r1
    for n in range(2, 8): keep(0x2002 | n << 4, 0x7004)
    for word in (0x0132, 0x0142, 0x013A, 0x0112, 0x01FA, 0x010A, 0x011A, 0x012A, 0x015A, 0x016A): keep(word, 0x2012, 0x7004)    # ssr spc sgr gbr dbr mach macl pr fpul fpscr
    code.literal(1, 0xFF000024); keep(0x6112, 0x2012, 0x7004)
    code.literal(1, 0xFF000020); keep(0x6112, 0x2012, 0x7004)
    code.literal(1, 0xFF00000C); keep(0x6112, 0x2012, 0x7004)
    add(0x016A)                                         # sts fpscr, r1
    code.literal(2, 0x00200000); add(0x2129, 0x416A)    # and r2, r1; lds r1, fpscr: plain, with the same bank in front
    for bank in range(2):
        for n in range(16): keep(0xF00A | n << 4, 0x7004)
        add(0xFBFD)
    # The next one: its record, and its state from the inputs.
    code.literal(1, BASE + 0xF00); add(0x6212)          # r2: this record
    code.literal(3, RECORD); add(0x323C, 0x2122)
    code.literal(1, BASE + 0xF04); add(0x6012)          # r0: the inputs
    add(0x6203)
    code.literal(3, 0x100); add(0x323C, 0x2122)
    code.literal(1, 0xFF00000C); add(0xE200, 0x2122)    # tea and tra: 0
    code.literal(1, 0xFF000020); add(0x2122)
    add(0xE100, 0x416A)
    for bank in range(2):
        for n in range(16): add(0xF009 | n << 8)
        add(0xFBFD)
    for word in (0x4037, 0x4047, 0x4017, 0x40F6, 0x4006, 0x4016, 0x4026, 0x4056, 0x4066): add(word)      # ssr spc gbr dbr mach macl pr fpul fpscr
    for n in range(8): add(0x4087 | n << 4)
    for n in range(8, 16): add(0x6006 | n << 8)
    for n in range(2, 8): add(0x6006 | n << 8)
    add(0x002B, 0x0009)                                 # rte
    put(0x100, code.bytes(0x300, 0x0009))
    struct.pack_into("<II", image, 0xF00, BASE + OUTPUTS, BASE + INPUTS)

    for index in range(PROGRAMS):
        window = 0x0C000000 + DATA + index * WINDOW
        isUser = chance.random() < 0.2
        number = lambda: chance.choice(SPECIAL) if chance.random() < 0.5 else chance.getrandbits(32) if chance.random() < 0.5 else struct.unpack("<I", struct.pack("<f", chance.uniform(-100, 100)))[0]
        whole = lambda: chance.choice([0, 1, 2, 31, 32, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF, 0xFFFFFFE0, 0xFFFFFFF1, 0x7FFF, 0x8000, 0xFFFF8000]) if chance.random() < 0.4 else chance.getrandbits(32)
        mode = chance.random()
        fpscr = chance.getrandbits(1) | chance.getrandbits(1) << 18 | chance.getrandbits(1) << 21 | (1 << 19 if mode < 0.4 else 1 << 20 if mode < 0.6 else 0) | chance.choice([0, 0, 0, 0, 1 << 11, 1 << 10, 3 << 10])
        inputs = [number() for _ in range(32)]
        if fpscr >> 19 & 1:                              # doubles that say something
            for place in range(0, 32, 2):
                if chance.random() < 0.6: inputs[place + 1], inputs[place] = struct.unpack("<II", struct.pack("<d", chance.uniform(-1e3, 1e3) * 2.0 ** chance.choice([0, 0, 0, -500, 500, -1000, 1000, -30, 100, 127, -127, -140])))
        inputs += [(0 if isUser else 0x40000000) | chance.getrandbits(2) | chance.getrandbits(2) << 8 | 0xF0 | (0x8000 if chance.random() < 0.05 else 0), 0x0C000000 + CODE + index * SLOT, window + 64, whole(), whole(), whole(), whole(), whole(), fpscr]
        inputs += [whole() for _ in range(8 + 8 + 6)]
        assert len(inputs) * 4 <= 0x100
        struct.pack_into("<%dI" % len(inputs), image, INPUTS + index * 0x100, *inputs)
        for place in range(0, WINDOW, 4): struct.pack_into("<I", image, DATA + index * WINDOW + place, number())
        put(CODE + index * SLOT, program(chance, 0x0C000000 + CODE + index * SLOT, window, fpscr >> 19 & 1, fpscr >> 20 & 1).bytes(SLOT))
    struct.pack_into("<2I", image, INPUTS + PROGRAMS * 0x100 + 32 * 4, 0x400000F0, 0x0C000000 + CODE + PROGRAMS * SLOT)
    put(CODE + PROGRAMS * SLOT, struct.pack("<2H", 0xAFFE, 0x0009))      # and then it stays there
    return bytes(image)


def program(chance, at, window, isDouble, isPairs):
    code = Code(at)
    pick, low = chance.choice, lambda: chance.randrange(16)

    def address(register, size):
        place = window + chance.randrange(4, 48) * 4 // size * size
        if chance.random() < 0.04: place += pick([1, 2, 3, 4])
        if chance.random() < 0.3: place |= pick([0x80000000, 0xA0000000])
        code.literal(register, place)

    def plain():  # without memory
        kind = chance.random()
        n, m = low(), low()
        if kind < 0.35 and isDouble: return 0xF000 | (n & 14) << 8 | (m & 14) << 4 | pick([0, 1, 2, 3, 4, 5, 12, 0, 1, 2, 3])     # else it is undefined
        if kind < 0.35: return 0xF000 | n << 8 | m << 4 | pick([0, 1, 2, 3, 4, 5, 12, 14, 14, 0, 1, 2, 3])
        if kind < 0.45 and isDouble: return 0xF00D | (n & 14) << 8 | pick([0, 1, 2, 3, 4, 5, 6, 10, 11]) << 4
        if kind < 0.45: return 0xF00D | n << 8 | pick([0, 1, 2, 3, 4, 5, 6, 8, 9]) << 4
        if kind < 0.47 and not isDouble: return 0xFBFD
        if kind < 0.60: return 0x2000 | n << 8 | m << 4 | pick([7, 8, 9, 10, 11, 12, 13, 14, 15])
        if kind < 0.75: return 0x3000 | n << 8 | m << 4 | pick([0, 2, 3, 5, 6, 7, 8, 10, 11, 12, 13, 14, 15])
        if kind < 0.80: return 0x6000 | n << 8 | m << 4 | pick([3, 7, 8, 9, 10, 11, 12, 13, 14, 15])
        if kind < 0.88: return 0x4000 | n << 8 | pick([0, 1, 8, 9, 0x10, 0x11, 0x15, 0x18, 0x19, 0x20, 0x21, 0x24, 0x25, 0x28, 0x29, m << 4 | 12, m << 4 | 13])
        if kind < 0.91: return pick([0x7000 | n << 8, 0xE000 | n << 8, 0x8800, 0xC800, 0xC900, 0xCA00, 0xCB00]) | chance.randrange(256)
        if kind < 0.94: return pick([0x0008, 0x0018, 0x0028, 0x0048, 0x0058, 0x0019, 0x0009, 0x0029 | n << 8, 0x0007 | n << 8 | m << 4])
        if kind < 0.97: return n << 8 | pick([0x12, 0x32, 0x42, 0xFA, 0x0A, 0x1A, 0x2A, 0x5A, 0x82 | (m & 7) << 4])
        if kind < 0.995: return 0x4000 | n << 8 | pick([0x3E, 0x4E, 0xFA, 0x0A, 0x1A, 0x2A, 0x5A, 0x8E | (m & 7) << 4])
        return 0xFFFD

    def memory():
        n, m = low(), chance.randrange(1, 16)
        kind = pick([k for k in range(12) if not isPairs or k not in (7, 8)])
        if kind == 0: s = chance.randrange(3); address(m, 1 << s); code.add(0x6000 | n << 8 | m << 4 | s | pick([0, 4]))
        elif kind == 1: s = chance.randrange(3); address(m, 1 << s); code.add(0x2000 | m << 8 | n << 4 | s | pick([0, 4]))
        elif kind == 2: address(m, 4); code.add(pick([0x5000 | n << 8 | m << 4, 0x1000 | m << 8 | n << 4]) | chance.randrange(16))
        elif kind == 3: s = chance.randrange(3); address(m, 1 << s); code.add(0xE000 | chance.randrange(0, 8) * 4, pick([0x000C | n << 8 | m << 4, 0x0004 | m << 8 | n << 4]) | s)
        elif kind == 4: s = chance.randrange(2); address(m, 1 << s); code.add(pick([0x8000, 0x8400]) | s << 8 | m << 4 | chance.randrange(16))
        elif kind == 5: s = chance.randrange(3); code.add(pick([0xC000, 0xC400]) | s << 8 | chance.randrange(16))
        elif kind == 6: code.add(0xE000 | chance.randrange(32), pick([0xCC00, 0xCD00, 0xCE00, 0xCF00]) | chance.randrange(256))
        elif kind == 7: address(m, 8); code.add(0xF000 | pick([n << 8 | m << 4 | pick([8, 9]), m << 8 | n << 4 | pick([10, 11])]))
        elif kind == 8: address(m, 8); code.add(0xE000 | chance.randrange(0, 4) * 8, 0xF000 | pick([n << 8 | m << 4 | 6, m << 8 | n << 4 | 7]))
        elif kind == 9: s = pick([2, 4]); address(m, s); other = pick([k for k in range(1, 16) if k != m] + [m]); (address(other, s) if other != m else None); code.add(*[0x0048] * (s == 4), (0x000F if s == 4 else 0x400F) | other << 8 | m << 4)
        elif kind == 10: address(m, 4); code.add(0x4000 | m << 8 | pick([0x02, 0x12, 0x22, 0x52, 0xF2, 0x13, 0x33, 0x43, 0x83 | (n & 7) << 4, 0x06, 0x16, 0x26, 0x56, 0x37, 0x47, 0xF6, 0x87 | (n & 7) << 4, 0x1B]))
        else: code.literal(m, window + 64); code.add(pick([0x00C3, 0x0093, 0x00A3, 0x00B3, 0x0083]) | m << 8)

    for _ in range(chance.randrange(4, 22)):
        kind = chance.random()
        if kind < 0.05: code.literal(low(), 0); code.literals[-1] = (code.literals[-1][0], chance.getrandbits(32) >> chance.randrange(31) | 1); code.add(0x3004 | low() << 8 | (code.words[-1] >> 8 & 15) << 4)     # DIV1; its T and Q are wrong there for a divisor of 0
        elif kind < 0.68: code.add(plain())
        elif kind < 0.88: memory()
        elif kind < 0.97:
            over, how = chance.randrange(0, 5), chance.randrange(4)
            slot = plain() if chance.random() < 0.93 else pick([0xC300, 0xA000, 0x000B, 0xD001, 0x9001, 0xC701, 0x8901, 0x0023])
            if how == 0: code.add(pick([0x8900, 0x8B00]) | over, *[plain() for _ in range(over + 1)])
            elif how == 1: code.add(pick([0x8D00, 0x8F00]) | over, slot, *[plain() for _ in range(over)])
            elif how == 2: code.add(pick([0xA000, 0xB000]) | over, slot, *[plain() for _ in range(over)])
            else:
                register, word = low(), pick([0x402B, 0x400B, 0x0023, 0x0003, 0x000B])
                after = at + len(code.words) * 2 + (2 if word != 0x000B else 4) + 4 + over * 2
                if word == 0x000B: code.literal(register, after); code.add(0x402A | register << 8, 0x000B)
                else: code.literal(register, after if word >> 12 else over * 2); code.add(word | register << 8)
                code.add(slot, *[plain() for _ in range(over)])
        else: code.add(0xC700 | chance.randrange(16))
    return code


def known(one, other):
    """Where QEMU does not do what the manual says, in a record of ours and one of its: the names that are not to be compared, or None for all."""
    if one["fpscr"] & 0x20000: return None              # 6.5: a denormalized number without DN is an FPU error, which it does not know
    if one["expevt"] != 0x160 and other["pr"] == one["spc"] + 4: return {"pr"}      # 5.6.4: a call whose slot goes wrong leaves PR as it was
    return set()


def compare(seed, folder, limit):
    image = build(seed)
    path = os.path.join(folder, "sh4-%d" % seed)
    with open(path + ".in", "wb") as file: file.write(image)
    subprocess.run([os.path.join(folder, "run"), path + ".in", path + ".own", str(PROGRAMS * 700), path + ".else"], check=True, timeout=100)
    commands = "pmemsave 0x0C000000 %d \"%s\"\nquit\n" % (len(image), path + ".its")
    machine = subprocess.Popen(["qemu-system-sh4", "-M", "r2d", "-display", "none", "-serial", "null", "-monitor", "stdio", "-device", "loader,file=%s,addr=0x0C000000,force-raw=on" % (path + ".in"), "-device", "loader,addr=0x8C000000,cpu-num=0"],
                               stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    try:
        import time
        time.sleep(2)
        machine.communicate(commands, timeout=60)
    finally: machine.kill()
    if not os.path.exists(path + ".its"): sys.exit("QEMU did not say what it did with %s" % path)
    own, its = open(path + ".own", "rb").read(), open(path + ".its", "rb").read()
    leftOut = {int(line) for line in open(path + ".else")}
    bad = done = 0
    for index in range(PROGRAMS):
        place = OUTPUTS + (index + 1) * RECORD          # the first record is of the start
        one, other = (struct.unpack_from("<%dI" % len(NAMES), data, place) for data in (own, its))
        done += one[NAMES.index("spc")] != 0
        one, other = list(one), list(other)
        for record in (one, other): record[NAMES.index("fpscr")] &= ~0x300C
        left = known(dict(zip(NAMES, one)), dict(zip(NAMES, other)))
        if left is None or index in leftOut: continue
        global compared
        compared += 1
        differences = ["%s %08x not %08x" % (name, a, b) for name, a, b in sorted(zip(NAMES, one, other), key=lambda three: three[0] not in ("spc", "expevt", "ssr", "fpscr")) if a != b and name not in left]
        window = DATA + index * WINDOW
        differences += ["memory+%d %08x not %08x" % ((k,) + tuple(struct.unpack_from("<I", data, window + k)[0] for data in (own, its))) for k in range(0, WINDOW, 4) if own[window + k:window + k + 4] != its[window + k:window + k + 4]]
        if differences:
            bad += 1
            if bad <= limit: print("seed %d, program %d: %s" % (seed, index, "; ".join(differences[:8])))
    if done != PROGRAMS: print("seed %d: only %d programs were run" % (seed, done)); bad += 1
    if not bad:
        for end in (".in", ".own", ".its", ".else"): os.remove(path + end)
    return bad


if __name__ == "__main__":
    compared = 0
    folder, first, count = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
    with concurrent.futures.ThreadPoolExecutor(6) as pool: bad = sum(pool.map(lambda seed: compare(seed, folder, 6), range(first, first + count)))
    print("%d programs for the SH-4 from seed %d on, %d of them compared: %d different" % (count * PROGRAMS, first, compared, bad))
    sys.exit(bad > 0)
