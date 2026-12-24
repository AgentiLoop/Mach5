# Compares what Tests/Web/space.html says when a GPU draws with what it says when the processor does: space.py PROCESSOR GPU
import re, sys

def scenes(path):
    text = open(path, errors='replace').read()
    for line in text.splitlines():
        if line.startswith('BAD'): print(path, line)
    if 'space done' not in text: print(path, 'did not come to its end:', text[-300:])
    return {name: (int(about), bytes.fromhex(pixels)) for name, about, pixels in re.findall(r'scene (.*) (\d+) ([0-9a-f]{8192})', text)}

wanted, got = scenes(sys.argv[1]), scenes(sys.argv[2])
bad = [name for name in wanted if name not in got]
for name in bad: print('MISSING', name)
for name, (about, pixels) in wanted.items():
    if name not in got: continue
    other = got[name][1]
    wrong = [at for at in range(0, len(pixels), 4) if max(abs(a - b) for a, b in zip(pixels[at:at + 4], other[at:at + 4])) > 2]
    if len(wrong) > about:
        bad.append(name)
        at = wrong[0]
        print(f'WRONG {name}: {len(wrong)} of 1024 pixels; at {at // 4 % 32}, {at // 128}: {list(other[at:at + 4])}, not {list(pixels[at:at + 4])}')
        if '-v' in sys.argv:
            for y in reversed(range(32)): print('   ' + ''.join('.#'[y * 128 + x * 4 in set(wrong)] for x in range(32)))
print(f'{len(wanted)} scenes, {len(bad)} not right')
sys.exit(bool(bad) or not wanted)
