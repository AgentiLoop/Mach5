#!/usr/bin/env python3
"""Brings X51's QuickJS (Web/QuickJS) up to date, and the JIT with it.

    updatequickjs.py                the newest release of quickjs-ng
    updatequickjs.py 0.19.0         that one
    updatequickjs.py FOLDER         one that is here already
    updatequickjs.py --check        only says whether there is a newer release
    updatequickjs.py --automatic    what ./build.sh begins with: if there is a newer release, brings it here

First learnjit.py finds out what of the JIT fits the new one, with the release's own tests, too. Then its files take the
place of the old ones, unchanged, and what runs scripts is built. If that fails, everything is put back.
Not tested by this: the web pages. Afterwards: ./build.sh and Tests/arm64.sh WebEngineTests BrowserTests.

--automatic is stricter, as nobody looks at it: the tests of the web engine have to pass, and the JIT has to fit. It
commits what it changed, and only that. What did not work is tried again a day later, not in every build.
"""
import fcntl
import json
import os
import re
import shutil
import signal
import subprocess
import sys
import tarfile
import tempfile
import time
import urllib.request

sys.dont_write_bytecode = True
import addjit

X51 = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
PLACE = os.path.join(X51, "Web", "QuickJS")
PARTS = ["quickjs.c", "libregexp.c", "libunicode.c", "dtoa.c"]
PROJECT = "quickjs-ng/quickjs"
REFUSED = os.path.join(X51, "Build", "QuickJSRefused")     # the version that did not work, and when that was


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


def newer_release():
    """Its version, or None. Takes five seconds at most."""
    answer = subprocess.run(["curl", "-sI", "-m", "5", f"https://github.com/{PROJECT}/releases/latest"], capture_output=True, text=True).stdout
    found = re.search(r"^location: .*/tag/v?(\d+(?:\.\d+)+)\s*$", answer, re.M | re.I)
    here = version_of(PLACE)
    if not found:
        tell(f"could not find out whether there is a newer QuickJS than {here}")
    elif [int(part) for part in found.group(1).split(".")] > [int(part) for part in here.split(".")]:
        tell(f"QuickJS {found.group(1)} is out, X51 has {here}")
        return found.group(1)
    else:
        tell(f"there is no newer QuickJS than {here}")
    return None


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


def web_engine_works():
    """Ten minutes at most, most of which is for compiling: with a QuickJS that is wrong a page may never be done."""
    with tempfile.TemporaryFile("w+") as said:
        tests = subprocess.Popen(["swift", "test", "-c", "release", "--filter", "WebEngineTests"], cwd=os.path.dirname(X51), stdin=subprocess.DEVNULL, stdout=said, stderr=said, start_new_session=True)
        try:
            is_right = tests.wait(600) == 0
        except subprocess.TimeoutExpired:
            tell("they do not come to an end")
            is_right = False
        finally:
            if tests.poll() is None:
                os.killpg(tests.pid, signal.SIGKILL)
                tests.wait()
        if not is_right:
            said.seek(0)
            print("".join([line[:300].rstrip() + "\n" for line in said if "error:" in line][:5]), end="", flush=True)
    return is_right


def install(folder, is_automatic=False):
    """Why it did not work, or None. In that case, or if it is interrupted, everything is as before."""
    old, new, known = version_of(PLACE), version_of(folder), addjit.Known().path
    tools = os.path.dirname(os.path.abspath(__file__))
    with tempfile.TemporaryDirectory() as scratch:
        kept = os.path.join(scratch, "before")
        shutil.copytree(PLACE, kept)
        shutil.copyfile(known, os.path.join(scratch, "Known"))
        is_done = False
        try:
            if subprocess.call([sys.executable, os.path.join(tools, "learnjit.py"), folder]):
                return "it could not be learned"
            if is_automatic and not addjit.CORE <= addjit.QuickJS(folder).right(addjit.Known()):
                return "scripts would run without the JIT; it has to be changed by hand first"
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
                    return f"X51 cannot be built with it for {processor}\n" + "\n".join([line for line in result.stderr.split("\n") if "error" in line][:10])
            if is_automatic:
                tell("testing the web engine with it")
                if not web_engine_works():
                    return "the web engine's tests do not pass with it"
            is_done = True
            return None
        finally:
            if not is_done:
                shutil.rmtree(PLACE)
                shutil.copytree(kept, PLACE, copy_function=shutil.copyfile)     # new dates, so that make sees them
                shutil.copyfile(os.path.join(scratch, "Known"), known)


def git(*arguments):
    return subprocess.run(["git", *arguments], cwd=X51, capture_output=True, text=True)


def update_automatically():
    """Whatever happens, the build goes on: with the new QuickJS or with the old one."""
    os.makedirs(os.path.dirname(REFUSED), exist_ok=True)
    with open(REFUSED + ".lock", "a+") as lock:
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            tell("waiting for another build, which is at this")
            fcntl.flock(lock, fcntl.LOCK_EX)
        # Something is in this file only while a new one is brought here: whoever did that before was killed in the middle.
        places = ["Web/QuickJS", "Web/Jit/Known"]
        if os.path.getsize(lock.name):
            tell("the last time this was cut off; putting back what it left")
            git("checkout", "HEAD", "--", *places)
            git("clean", "-fdq", "--", places[0])
            lock.truncate(0)
        version = newer_release()
        if not version:
            return
        if os.path.exists(REFUSED) and time.time() - os.path.getmtime(REFUSED) < 86400:
            with open(REFUSED) as file:
                refused, _, reason = file.read().partition("\n")
            if refused == version:
                return tell(f"it did not work, and is tried again tomorrow: {reason}")
        if git("status", "--porcelain", "--", *places).stdout.strip():
            return tell("not brought here: somebody has changed " + " or ".join(places))
        tell("bringing it here; that takes some minutes")
        lock.write(version)
        lock.flush()
        signal.signal(signal.SIGTERM, lambda *_: sys.exit("updatequickjs: stopped"))
        signal.signal(signal.SIGHUP, lambda *_: sys.exit("updatequickjs: stopped"))
        try:
            with tempfile.TemporaryDirectory() as scratch:
                reason = install(fetch(version, scratch), is_automatic=True)
        except Exception as problem:
            reason = f"{type(problem).__name__}: {problem}"
        except BaseException:
            lock.truncate(0)        # everything has been put back
            raise
        if reason:
            lock.truncate(0)
            with open(REFUSED, "w") as file:
                file.write(version + "\n" + reason)
            return tell(f"QuickJS stays {version_of(PLACE)}: {reason}")
        git("add", "--", *places)
        lock.truncate(0)
        result = git("commit", "-m", f"QuickJS-ng {version}, unchanged; brought here by build.sh, learned and tested (Tools/updatequickjs.py)", "--", *places)
        tell(f"QuickJS is {version} now" + (", committed" if result.returncode == 0 else "; it could not be committed: " + result.stderr.strip()[:200]))


def main():
    if sys.argv[1:] == ["--check"]:
        newer_release()
        return
    if sys.argv[1:] == ["--automatic"]:
        return update_automatically()
    if len(sys.argv) > 2 or (len(sys.argv) == 2 and sys.argv[1].startswith("-")):
        sys.exit(__doc__)
    wish = sys.argv[1] if len(sys.argv) == 2 else None
    with tempfile.TemporaryDirectory() as scratch:
        folder = wish if wish and os.path.isdir(wish) else fetch(wish and wish.lstrip("v"), scratch)
        if not folder:
            return
        reason = install(folder)
        if reason:
            sys.exit(f"updatequickjs: QuickJS stays {version_of(PLACE)}: {reason}")
        subprocess.call([sys.executable, os.path.join(X51, "Tools", "addjit.py"), PLACE, "--check"])
        tell(f"QuickJS is {version_of(PLACE)} now. Next: ./build.sh and Tests/arm64.sh WebEngineTests BrowserTests")


if __name__ == "__main__":
    main()
