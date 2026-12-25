# Compares what Tests/Compiler/kernels.c says when the processor calculates with what it says when a GPU does: kernels.py PROCESSOR GPU. No line: it is the same.
import struct, sys

def read(path): return {line.split()[1]: [struct.unpack('<f', struct.pack('<I', int(word, 16)))[0] for word in line.split()[2:]] for line in open(path) if line.startswith('kernel ')}

wanted, got = read(sys.argv[1]), read(sys.argv[2])
if not wanted: print('the processor said nothing')
for name, numbers in wanted.items():
    others = got.get(name, [])
    wrong = [at for at, (one, other) in enumerate(zip(numbers, others)) if not (one == other or (one != one and other != other) or abs(one - other) <= 1e-3 * max(1, abs(one)))]
    if len(others) != len(numbers) or wrong: print(f'kernel {name}: {len(wrong)} of {len(numbers)} are wrong', [(at, others[at], numbers[at]) for at in wrong[:3]])
