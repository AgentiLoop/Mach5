#!/usr/bin/env python3
"""Finds out where the JIT (Web/Jit) fits a QuickJS it has not met, by trying, and remembers it in Web/Jit/Known.

    learnjit.py QUICKJS             the folder with quickjs.c; a whole release of QuickJS brings its own tests, too

addjit.py starts this by itself when X51 is built with another QuickJS. Every place whose source is new is tried:
the same scripts are run by that QuickJS alone and with the JIT, every function translated at once and memory checked
(Tests/Jit). All new places are tried together first; if something is different, by halves, until those that are to
blame are alone. They are left to QuickJS's own source from then on. A way of the JIT's counts as right only if the
scripts went it: one that was never tried is left out as well.

It cannot learn new machine code: what was found wrong stays slower until Jit.c or Arm64.h is changed, and is then tried again.
"""
import concurrent.futures
import glob
import os
import platform
import re
import shutil
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
import addjit
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "Tests", "Jit"))
import fuzz

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
TESTS = os.path.join(ROOT, "Tests", "Jit")
FLAGS = ["-w", "-DNDEBUG", "-D_GNU_SOURCE", "-fwrapv", "-funsigned-char"]
CHECKED = ["-O1", "-g", "-fsanitize=address", "-DJIT_HOT=2", "-DJIT_SHORT=0", "-DJIT_LEARN"]
RANDOM_PROGRAMS = 600


def tell(text):
    print("learnjit: " + text, flush=True)


class Laboratory:
    def __init__(self, quickjs, folder):
        self.quickjs, self.folder = quickjs, folder
        self.has_own_tests = os.path.exists(os.path.join(quickjs.folder, "qjs.c")) and os.path.isdir(os.path.join(quickjs.folder, "tests"))
        self.expected, self.counterexamples, self.round = {}, [], 0

    @staticmethod
    def is_right(said, expected):
        return said is not None and expected is not None and fuzz.is_same(expected, said)

    def path(self, name):
        return os.path.join(self.folder, name)

    def compile(self, name, source, flags):
        """The error, or None. `name` runs a file; `name`-own, if there is QuickJS's qjs, its tests."""
        folder = self.quickjs.folder
        include = ["-I" + folder, "-I" + addjit.JIT_FOLDER, "-I" + self.folder]
        engine = self.path(name + ".o")
        result = subprocess.run(["clang", *FLAGS, *include, *flags, "-c", source, "-o", engine], capture_output=True, text=True)
        if result.returncode:
            return result.stderr
        parts = [os.path.join(folder, part + ".c") for part in ("libregexp", "libunicode", "dtoa")]
        programs = [(name, [os.path.join(TESTS, "run.c")])]
        if self.has_own_tests:
            programs.append((name + "-own", [os.path.join(folder, part) for part in ("quickjs-libc.c", "qjs.c", "gen/repl.c", "gen/standalone.c")]))
        for program, main in programs:
            result = subprocess.run(["clang", *FLAGS, *include, *flags, engine, *parts, *main, "-o", self.path(program)], capture_output=True, text=True)
            if result.returncode:
                if program == name:
                    return result.stderr
                self.has_own_tests = False
        return None

    def run(self, program, script, without=(), reach=None, seconds=300):
        environment = dict(os.environ, X51_JIT_WITHOUT=",".join(map(str, without)), ASAN_OPTIONS="detect_leaks=0:allocator_may_return_null=1")
        if reach:
            environment["X51_JIT_REACH"] = reach
        is_own = program.endswith("-own")
        try:
            result = subprocess.run([self.path(program), *(["--std"] if is_own else []), script], capture_output=True, env=environment, timeout=seconds, cwd=self.quickjs.folder if is_own else self.folder)
        except subprocess.TimeoutExpired:
            return None
        return (result.returncode,) if is_own else (result.returncode, result.stdout)

    def prepare(self):
        """What QuickJS alone says."""
        self.each = os.path.join(TESTS, "each.js")
        self.expected[self.each] = self.run("plain", self.each)
        if self.expected[self.each] is None or self.expected[self.each][0] != 0:
            raise RuntimeError("Tests/Jit/each.js does not run with this QuickJS alone")
        self.own = []
        if self.has_own_tests:
            scripts = [path for path in sorted(glob.glob(os.path.join(self.quickjs.folder, "tests", "*.js"))) if not re.search(r"fixture|worker|assert\.js|microbench|wasi", path)]
            with concurrent.futures.ThreadPoolExecutor(6) as pool:
                for path, result in zip(scripts, pool.map(lambda path: self.run("plain-own", path, seconds=60), scripts)):
                    if result == (0,):
                        self.expected[path] = result
                        self.own.append(path)

    def is_same(self, without, count=RANDOM_PROGRAMS, reach=None):
        """Whether the JIT, without these ways, does what QuickJS does."""
        self.round += 1
        for path in self.counterexamples:       # what was different once is likely to be again
            if not self.is_right(self.run("jit", path, without, seconds=60), self.expected[path]):
                return False
        if not self.is_right(self.run("jit", self.each, without, reach), self.expected[self.each]):
            return False
        with concurrent.futures.ThreadPoolExecutor(6) as pool:
            if not all(pool.map(lambda path: self.run("jit-own", path, without, seconds=120) == self.expected[path], self.own)):
                return False
        environment = dict(os.environ, X51_JIT_WITHOUT=",".join(map(str, without)), ASAN_OPTIONS="detect_leaks=0:allocator_may_return_null=1")
        workers = [subprocess.Popen([sys.executable, os.path.join(TESTS, "fuzz.py"), self.folder, str(self.round * 1000000 + worker * 10000), str(count // 6 + 1)], stdout=subprocess.DEVNULL, env=environment) for worker in range(6)]
        is_same = not any([worker.wait() for worker in workers])
        for path in glob.glob(self.path("wrong-*.js")):
            if path not in self.expected:
                self.expected[path] = self.run("plain", path, seconds=60)
                self.counterexamples.append(path)
        return is_same


def numbers_of_instructions(quickjs):
    """As the enumeration in quickjs.c: those that are never in finished bytecode are not counted."""
    with open(os.path.join(quickjs.folder, "quickjs-opcode.h")) as file:
        return {"OP_" + name: number for number, name in enumerate(re.findall(r"^DEF\(\s*(\w+),", file.read(), re.M))}


def functions_with_errors(errors, cases_path):
    """Which instructions' functions a compiler complained about."""
    with open(cases_path) as file:
        lines = file.read().split("\n")
    names = set()
    for number in re.findall(r"JitCases\.h:(\d+):\d+: (?:fatal )?error", errors):
        for index in range(int(number) - 1, -1, -1):
            match = re.match(r"static no_inline int (jitDo_\w+)\(", lines[index])
            if match:
                names |= set(re.findall(r"\[(OP_\w+)\] = " + match.group(1) + ",", "\n".join(lines)))
                break
    return names


def learn(quickjs, known, laboratory):
    """What is right and what is wrong of all that is new: two sets of places, the second with reasons."""
    new = quickjs.unknown(known)
    familiar = {name for name, _ in known.right}
    numbers = numbers_of_instructions(quickjs)
    right, wrong = quickjs.right(known) | new, {}

    def reject(names, reason):
        for name in names:
            right.discard(name)
            wrong["calls" if name in addjit.CALLS else name] = reason

    error = laboratory.compile("plain", os.path.join(quickjs.folder, "quickjs.c"), ["-O2"])
    if error:
        raise RuntimeError("this QuickJS cannot be compiled:\n" + error[-1500:])

    # Can it be compiled? An instruction that cannot stand alone is left to the interpreter.
    while True:
        quickjs.write(laboratory.folder, right)
        error = laboratory.compile("jit", laboratory.path("quickjs.c"), CHECKED)
        if not error:
            break
        blamed = {"case-" + name for name in functions_with_errors(error, laboratory.path("JitCases.h"))} & new & right
        if blamed:
            reject(blamed, "cannot be cut out")
        elif addjit.CALLS & new and addjit.CALLS <= right:
            reject(addjit.CALLS, "Jit.c cannot be compiled with it")
        else:
            return set(), {"core": "Jit.c cannot be compiled with it: " + "; ".join(dict.fromkeys(re.findall(r"error: (.*)", error)))[:300]}
    laboratory.prepare()

    # What can be switched off one by one: fast ways, and calls as a whole.
    ways = sorted((quickjs.fast - addjit.CORE) & new & right)
    units = [[name] for name in ways] + ([sorted(addjit.CALLS)] if addjit.CALLS & new and addjit.CALLS <= right else [])

    def without(accepted):
        names = [name for unit in units if unit not in accepted for name in unit]
        return sorted({numbers[name] for name in names if name in numbers} | ({0} if set(names) & addjit.CALLS else set()))

    def sift(suspects, accepted):
        """Adds those of the suspects that are right to the accepted."""
        if not suspects or laboratory.is_same(without(accepted + suspects), RANDOM_PROGRAMS // 2):
            return accepted + suspects
        if len(suspects) == 1:
            name = "calls" if suspects[0][0] in addjit.CALLS else suspects[0][0]
            tell(f"{name}: different")
            reject(suspects[0], "gives something else")
            return accepted
        half = len(suspects) // 2
        return sift(suspects[half:], sift(suspects[:half], accepted))

    accepted = units
    if not laboratory.is_same(without(units)):
        tell("something is different; looking for the place")
        if not laboratory.is_same(without([])):
            # Not a way that can be left out: something the machine code does everywhere, or a function cut out.
            return set(), {"core": "gives something else"}
        accepted = sift(units, [])

    # Once more with other programs, and with a note of where they went.
    reach = laboratory.path("reach")
    if not laboratory.is_same(without(accepted), 3 * RANDOM_PROGRAMS, reach):
        raise RuntimeError("different again where it was the same before; nothing has been noted")
    gone = {}
    with open(reach) as file:
        for line in file:
            number, way, _ = map(int, line.split())
            gone.setdefault(number, set()).add(way)
    for name in ways:
        if name in right:
            count, needed = len(gone.get(numbers[name], set()) - {255}), known.reach.get(name, 1)
            if count < needed:
                reject([name], f"{count} of {needed} ways were tried")
            else:
                known.reach.setdefault(name, count)
    if addjit.CORE & new:
        # Right, but perhaps only because it always turns back.
        idle = [name for name, needed in sorted(known.reach.items()) if name in right and len(gone.get(numbers.get(name), set()) - {255}) < needed]
        if idle:
            tell("right but no faster any more, Jit.c has to be looked at: " + ", ".join(idle))
    if addjit.CALLS & new and addjit.CALLS <= right and not gone.get(0):
        reject(addjit.CALLS, "never tried")
    for name in quickjs.cut & new & right:
        # The function is QuickJS's own; but how a new instruction uses the stack has to have been seen.
        if familiar and name not in familiar and not gone.get(numbers.get(name[5:]), set()):
            reject([name], "a new instruction, never tried")
    return right & new, wrong


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    if platform.system() != "Darwin" or platform.machine() != "arm64":
        sys.exit("learnjit: needs a Mac with an Apple processor")
    folder = os.path.abspath(sys.argv[1])
    try:
        quickjs = addjit.QuickJS(folder)
    except addjit.DoesNotFit as problem:
        sys.exit(f"learnjit: the JIT has no place in this QuickJS: {problem}")
    known = addjit.Known()
    new = quickjs.unknown(known)
    if not new:
        tell("nothing new")
        return
    places = sorted(name for name in new if not name.startswith("case-") or name[5:] not in new)
    tell(f"{len(places)} places are new: " + (", ".join(places) if len(places) < 40 else "a QuickJS never met"))
    scratch = tempfile.mkdtemp(prefix="learnjit-")
    try:
        right, wrong = learn(quickjs, known, Laboratory(quickjs, scratch))
    except RuntimeError as problem:
        sys.exit(f"learnjit: {problem}\nlearnjit: its files are in {scratch}")
    for name in right:
        known.right.add((name, quickjs.prints.get(name, "missing")))
    for name in wrong:
        known.wrong.add((name, quickjs.prints.get(name, "missing"), known.jit))
    known.write()
    shutil.rmtree(scratch)
    if "core" in wrong:
        tell("the JIT does not fit this QuickJS; scripts run without it")
    else:
        tell(f"{len(right)} learned" + (f", {len(wrong)} left to QuickJS:" if wrong else ""))
    for name, reason in sorted(wrong.items()):
        tell(f"    {name}: {reason}")


if __name__ == "__main__":
    main()
