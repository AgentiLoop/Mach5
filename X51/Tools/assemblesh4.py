#!/usr/bin/env python3
"""A small assembler for the SH-4, as there is no compiler for it here: assemblesh4.py SOURCE NAME > HEADER, or SOURCE -o PROGRAM
One instruction a line, `label:`, `.long VALUE|label ...`, `.float VALUE ...`, `.space N`, `.align N`; `mov.l label,rN` and `mova label,r0` find their place themselves."""
import re, struct, sys

BASE = 0x8C010000
R, N, F = r"r(\d+)", r"#(-?\w+)", r"fr(\d+)"
FORMS = [(p.replace(" ", r"\s+", 1) + "$", f) for p, f in [
    ("mov " + N + "," + R, lambda i, n: 0xE000 | n << 8 | i & 255), ("add " + N + "," + R, lambda i, n: 0x7000 | n << 8 | i & 255),
    ("mov " + R + "," + R, lambda m, n: 0x6003 | n << 8 | m << 4), ("add " + R + "," + R, lambda m, n: 0x300C | n << 8 | m << 4),
    ("sub " + R + "," + R, lambda m, n: 0x3008 | n << 8 | m << 4), ("or " + R + "," + R, lambda m, n: 0x200B | n << 8 | m << 4),
    ("tst " + R + "," + R, lambda m, n: 0x2008 | n << 8 | m << 4), ("cmp/eq " + R + "," + R, lambda m, n: 0x3000 | n << 8 | m << 4),
    (r"mov\.l @" + R + "," + R, lambda m, n: 0x6002 | n << 8 | m << 4), (r"mov\.l @" + R + r"\+," + R, lambda m, n: 0x6006 | n << 8 | m << 4),
    (r"mov\.l " + R + ",@" + R, lambda m, n: 0x2002 | n << 8 | m << 4), (r"mov\.w " + R + ",@" + R, lambda m, n: 0x2001 | n << 8 | m << 4), (r"mov\.b " + R + ",@" + R, lambda m, n: 0x2000 | n << 8 | m << 4),
    (r"mov\.l " + R + r",@\((\d+)," + R + r"\)", lambda m, d, n: 0x1000 | n << 8 | m << 4 | d // 4), (r"mov\.l @\((\d+)," + R + r"\)," + R, lambda d, m, n: 0x5000 | n << 8 | m << 4 | d // 4),
    (r"mov\.l " + R + ",@-" + R, lambda m, n: 0x2006 | n << 8 | m << 4), ("pref @" + R, lambda n: 0x0083 | n << 8), ("dt " + R, lambda n: 0x4010 | n << 8),
    ("shlr8 " + R, lambda n: 0x4019 | n << 8), ("shll2 " + R, lambda n: 0x4008 | n << 8), ("shll8 " + R, lambda n: 0x4018 | n << 8), ("shll16 " + R, lambda n: 0x4028 | n << 8),
    ("ldc " + R + ",vbr", lambda n: 0x402E | n << 8), ("ldc " + R + ",sr", lambda n: 0x400E | n << 8), ("stc sr," + R, lambda n: 0x0002 | n << 8),
    ("not " + R + "," + R, lambda m, n: 0x6007 | n << 8 | m << 4), (r"extu\.b " + R + "," + R, lambda m, n: 0x600C | n << 8 | m << 4), ("tst " + N + ",r0", lambda i: 0xC800 | i & 255),
    ("lds " + R + ",fpul", lambda n: 0x405A | n << 8), ("float fpul," + F, lambda n: 0xF02D | n << 8), ("fldi1 " + F, lambda n: 0xF09D | n << 8),
    ("fadd " + F + "," + F, lambda m, n: 0xF000 | n << 8 | m << 4), ("fsub " + F + "," + F, lambda m, n: 0xF001 | n << 8 | m << 4), ("fmul " + F + "," + F, lambda m, n: 0xF002 | n << 8 | m << 4),
    ("fcmp/gt " + F + "," + F, lambda m, n: 0xF005 | n << 8 | m << 4), ("fmov " + F + "," + F, lambda m, n: 0xF00C | n << 8 | m << 4),
    (r"fmov\.s @" + R + "," + F, lambda m, n: 0xF008 | n << 8 | m << 4), (r"fmov\.s @" + R + r"\+," + F, lambda m, n: 0xF009 | n << 8 | m << 4), (r"fmov\.s " + F + ",@" + R, lambda m, n: 0xF00A | n << 8 | m << 4),
    ("jmp @" + R, lambda n: 0x402B | n << 8), ("jsr @" + R, lambda n: 0x400B | n << 8)]]
PLAIN = {"nop": 9, "rts": 0x0B, "rte": 0x2B, "sleep": 0x1B, "sett": 0x18, "clrt": 8}
JUMPS = {"bt": 0x8900, "bf": 0x8B00, "bt/s": 0x8D00, "bf/s": 0x8F00, "bra": 0xA000, "bsr": 0xB000}

lines, labels, at = [], {}, BASE
for text in open(sys.argv[1]):
    text = text.split(";")[0].strip()
    if match := re.match(r"(\w+):\s*(.*)", text): labels[match[1]], text = at, match[2]
    if not text: continue
    if text.startswith(".align"): text = f".space {-at % int(text.split()[1])}"
    if text.startswith((".long", ".float")) and at & 3: sys.exit("not at a place for .long: " + text)
    lines.append((at, text))
    at += 4 * (len(text.split()) - 1) if text.startswith((".long", ".float")) else int(text.split()[1], 0) if text.startswith(".space") else 2
if any(place & 3 for name, place in labels.items() if name.startswith("L")): sys.exit("a constant is at an odd place")
code = bytearray()
for at, text in lines:
    if text.startswith(".long"):
        for word in text.split()[1:]: code += (labels[word] if word in labels else int(word, 0) & 0xFFFFFFFF).to_bytes(4, "little")
        continue
    if text.startswith(".float"): code += struct.pack("<" + "f" * (len(text.split()) - 1), *map(float, text.split()[1:])); continue
    if text.startswith(".space"): code += bytes(int(text.split()[1], 0)); continue
    name = text.split()[0]
    if name in PLAIN: value = PLAIN[name]
    elif name in JUMPS:
        far, most = (labels[text.split()[1]] - at - 4) // 2, 2048 if name[:2] in ("br", "bs") else 128
        if not -most <= far < most: sys.exit("too far: " + text)
        value = JUMPS[name] | far & (2 * most - 1)
    elif match := re.match(r"(mov\.l|mova)\s+([A-Za-z_]\w*),r(\d+)$", text):
        if match[2] not in labels: sys.exit("no such label: " + text)
        far = (labels[match[2]] - (at & ~3) - 4) // 4
        if not 0 <= far < 256: sys.exit("too far: " + text)
        value = (0xD000 | int(match[3]) << 8 if match[1] == "mov.l" else 0xC700) | far
    else:
        for pattern, form in FORMS:
            if match := re.match(pattern, text): value = form(*(int(one, 0) for one in match.groups())); break
        else: sys.exit("not known: " + text)
    code += value.to_bytes(2, "little")
if sys.argv[2] == "-o":
    with open(sys.argv[3], "wb") as file: file.write(code)
    sys.exit()
print(f"static const unsigned char {sys.argv[2]}[] = {{ {', '.join(map(str, code))} }};")
print("enum { " + ", ".join(f"{sys.argv[2]}_{name} = {place:#x}u - {BASE:#x}u" for name, place in labels.items()) + " };")
