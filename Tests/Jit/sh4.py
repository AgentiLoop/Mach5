#!/usr/bin/env python3
"""Random programs for the SH-4 of ct.gokart.games: the same with X51/Web/Jit/Sh4.h as in JavaScript? sh4.py FOLDER FIRST COUNT"""
import concurrent.futures
import os
import subprocess
import sys

folder, first, count = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "sh4.js")) as file:
    source = file.read()


def differs(seed):
    path = os.path.join(folder, f"sh4-{seed}.js")
    with open(path, "w") as file:
        file.write(source.replace("SEED", str(seed)))
    said = [subprocess.run([os.path.join(folder, program), path], capture_output=True, timeout=300) for program in ("plain", "jit")]
    if said[0].returncode == 0 and said[1].returncode == 0 and said[0].stdout.split(b"\n")[0] == said[1].stdout.split(b"\n")[0]:      # what is left differs, as fewer functions were made
        os.remove(path)
        return 0
    print(f"different: {path}", flush=True)
    return 1


with concurrent.futures.ThreadPoolExecutor(6) as pool:
    bad = sum(pool.map(differs, range(first, first + count)))
print(f"{count} programs for the SH-4 from {first} on: {bad} different", flush=True)
sys.exit(bad > 0)
