# Compares two outputs of Tests/Compiler/desktop.c: colors may be 4 of 255 apart, and one pixel in 64 may lie on an edge.
import sys
expected, got = (open(name).read().splitlines() for name in sys.argv[1:3])
first = next((i for i, line in enumerate(got) if line.startswith('triangles:')), 0)      # X51 says something before
got = [line for line in got[first:] if ':' in line or ' = ' in line or 'gives' in line or 'done' in line or 'PROBLEM' in line or line in expected]
if len(expected) != len(got): print(f"DIFF {len(got)} lines, not {len(expected)}")
for one, other in zip(expected, got):
    if one == other: continue
    if ': ' not in one or ': ' not in other or one.split(':')[0] != other.split(':')[0]:
        a, b = one.split(' = '), other.split(' = ')
        if len(a) == 2 and len(b) == 2 and a[0] == b[0] and abs(float(a[1]) - float(b[1])) <= 0.002 * max(1, abs(float(a[1]))): continue
        print(f"DIFF {other} | not {one}"); continue
    name, a, b = one.split(':')[0], one.split(':')[1].split(), other.split(':')[1].split()
    wrong = [i for i in range(64) if any(abs(int(a[i][p:p + 2], 16) - int(b[i][p:p + 2], 16)) > 4 for p in (0, 2, 4))]
    if len(wrong) > 1: print(f"DIFF {name}: {len(wrong)} pixels, as at {wrong[0] % 8}, {wrong[0] // 8}: {b[wrong[0]]}, not {a[wrong[0]]}")
