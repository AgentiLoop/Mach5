#!/usr/bin/env python3
"""Brings X51's QuickJS (Web/QuickJS) up to date, and the JIT with it.

    updatequickjs.py                the newest release of quickjs-ng
    updatequickjs.py 0.19.0         that one
    updatequickjs.py FOLDER         one that is here already
    updatequickjs.py --check        only says whether there is a newer release, as ./build.sh does at its end

First learnjit.py finds out what of the JIT fits the new one, with the release's own tests, too. Then its files take the
place of the old ones, unchanged, and what runs scripts is built. If that fails, everything is put back.
Not tested by this: the web pages. Afterwards: ./build.sh and Tests/arm64.sh WebEngineTests BrowserTests.
"""
import json
import os
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import urllib.request

sys.dont_write_bytecode = True
import addjit

X51 = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
PLACE = os.path.join(X51, "Web", "QuickJS")
PARTS = ["quickjs.c", "libregexp.c", "libunicode.c", "dtoa.c"]
PROJECT = "quickjs-ng/quickjs"


def tell(text):
    print("updatequickjs: " + text, flush=True)


def version_of(folder):
    with open(os.path.join(folder, "quickjs.h")) as file:
        text = file.read()
    return ".".join(re.search(r"define QJS_VERSION_" + part + r" (\d+)", text).group(1) for part in ("MAJOR", "MINOR", "PATCH"))


def fetch(version, folder):
    if not version:
        with urllib.request.urlopen(f"https://api.github.com/repos/{PROJECT}/releases/latest", timeout=60) as answer:
            version = json.load(answer)["tag_name"].lstrip("v")
        if version == version_of(PLACE):
            tell(f"{version} is the newest, and is here")
            return None
    tell(f"fetching {version}")
    with urllib.request.urlopen(f"https://github.com/{PROJECT}/archive/refs/tags/v{version}.tar.gz", timeout=300) as answer, tarfile.open(fileobj=answer, mode="r|gz") as archive:
        archive.extractall(folder, filter="data")
    return os.path.join(folder, os.listdir(folder)[0])


def check():
    """Changes nothing, takes five seconds at most, and is no reason for a build to fail."""
    answer = subprocess.run(["curl", "-sI", "-m", "5", f"https://github.com/{PROJECT}/releases/latest"], capture_output=True, text=True).stdout
    found = re.search(r"^location: .*/tag/v?(\d+(?:\.\d+)+)\s*$", answer, re.M | re.I)
    here = version_of(PLACE)
    if not found:
        tell(f"could not find out whether there is a newer QuickJS than {here}")
    elif [int(part) for part in found.group(1).split(".")] > [int(part) for part in here.split(".")]:
        tell(f"QuickJS {found.group(1)} is out, X51 has {here}. To update: X51/Tools/updatequickjs.py")
    else:
        tell(f"there is no newer QuickJS than {here}")


def needed_files(folder):
    """The parts and whatever of the folder they include."""
    files, waiting = set(), list(PARTS)
    while waiting:
        name = waiting.pop()
        if name in files or not os.path.exists(os.path.join(folder, name)):
            continue
        files.add(name)
        with open(os.path.join(folder, name)) as file:
            waiting += re.findall(r'^\s*#\s*include\s+"([^"/]+)"', file.read(), re.M)
    return files | {"LICENSE"}


def main():
    if sys.argv[1:] == ["--check"]:
        return check()
    if len(sys.argv) > 2 or (len(sys.argv) == 2 and sys.argv[1].startswith("-")):
        sys.exit(__doc__)
    wish = sys.argv[1] if len(sys.argv) == 2 else None
    with tempfile.TemporaryDirectory() as scratch:
        folder = wish if wish and os.path.isdir(wish) else fetch(wish and wish.lstrip("v"), scratch)
        if not folder:
            return
        old, new = version_of(PLACE), version_of(folder)
        tools = os.path.dirname(os.path.abspath(__file__))
        known_before = open(addjit.Known().path).read()
        if subprocess.call([sys.executable, os.path.join(tools, "learnjit.py"), folder]):
            sys.exit("updatequickjs: nothing has been changed")
        kept = os.path.join(scratch, "before")
        shutil.copytree(PLACE, kept)
        files = needed_files(folder)
        for name in os.listdir(PLACE):
            if os.path.isfile(os.path.join(PLACE, name)) and name not in files and not name.startswith("."):
                os.remove(os.path.join(PLACE, name))
        for name in files:
            shutil.copyfile(os.path.join(folder, name), os.path.join(PLACE, name))
        tell(f"{old} -> {new}: {len(files)} files; building what runs scripts")
        for processor, build in (("PowerPC", "Build"), ("Arm64", "Build/Arm64")):
            result = subprocess.run(["make", "-C", X51, "PROCESSOR=" + processor, f"{build}/Programs/js", f"{build}/Programs/webpage"], capture_output=True, text=True)
            if result.returncode:
                shutil.rmtree(PLACE)
                shutil.copytree(kept, PLACE)
                with open(addjit.Known().path, "w") as file:
                    file.write(known_before)
                errors = [line for line in result.stderr.split("\n") if "error" in line]
                sys.exit(f"updatequickjs: X51 cannot be built with it for {processor}; the old one is back\n" + "\n".join(errors[:10]))
        subprocess.call([sys.executable, os.path.join(tools, "addjit.py"), PLACE, "--check"])
        tell(f"QuickJS is {new} now. Next: ./build.sh and Tests/arm64.sh WebEngineTests BrowserTests")


if __name__ == "__main__":
    main()
