#!/usr/bin/env python3
"""Compile the guest AAC demux tests; compare local tutorial packets with ffprobe.
Run from anywhere: python3 Tests/mp4-audio.py
No downloads or media conversion. Test executables live in a temporary directory.
"""
import json
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parent.parent
with tempfile.TemporaryDirectory(prefix="mach5-mp4-audio-") as directory:
    executable = str(Path(directory) / "mp4-audio")
    arguments = ["clang", "-O2", "-Wall", "-Wextra", "-Werror", "-I", str(root / "X51/Shared"),
                 str(root / "Tests/mp4-audio.c"), "-o", executable]
    subprocess.run(arguments, check=True)
    files = [root / "Site/vidz/public/media" / name for name in
             ["install-x51-mac.mp4", "what-is-x51.mp4", "x51-origins.mp4"]]
    subprocess.run([executable, *map(str, files)], check=True)
    total = 0
    for path in files:
        ours = subprocess.check_output([executable, "--packets", str(path)], text=True)
        packets = [tuple(map(int, line.split(","))) for line in ours.splitlines()]
        reference = json.loads(subprocess.check_output([
            "ffprobe", "-v", "error", "-select_streams", "a:0", "-show_packets",
            "-show_entries", "packet=pts,duration,size,pos", "-of", "json", str(path)], text=True))
        expected = [tuple(int(packet[key]) for key in ["pts", "duration", "size", "pos"])
                    for packet in reference["packets"]]
        if packets != expected:
            raise AssertionError(f"Packet mismatch for {path.name}")
        total += len(packets)
        print(f"{path.name}: all {len(packets)} packet timestamps, durations, sizes and offsets match ffprobe", flush=True)
    sanitized = str(Path(directory) / "mp4-audio-sanitized")
    subprocess.run(["clang", "-O1", "-g", "-fsanitize=address,undefined", "-fno-omit-frame-pointer",
                    "-Wall", "-Wextra", "-Werror", "-I", str(root / "X51/Shared"),
                    str(root / "Tests/mp4-audio.c"), "-o", sanitized], check=True)
    subprocess.run([sanitized, *map(str, files)], check=True)
    print(f"PASS: {total} tutorial packets matched; sanitizer checks passed.")
