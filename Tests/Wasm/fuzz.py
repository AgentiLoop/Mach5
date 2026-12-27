#!/usr/bin/env python3
"""Random WebAssembly programs: fuzz.py FOLDER FIRST COUNT. Each is run by FOLDER/plain, which only interprets, and by those
that make machine code of it; results, traps, memory and globals must be the same. One that is not is kept in FOLDER/random."""
import os, random, subprocess, sys
from concurrent.futures import ThreadPoolExecutor

folder, first, count = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
T = ["i32", "i64", "f32", "f64"]
WHOLE = {"i32": ["0", "1", "-1", "2", "7", "8", "31", "32", "255", "256", "4095", "4096", "65535", "-2147483648", "2147483647", "0x55555555", "0xff00ff00", "0xfffff000", "12345678", "-4096"],
         "i64": ["0", "1", "-1", "2", "63", "64", "4096", "0xffffffff", "-9223372036854775808", "9223372036854775807", "0x00ff00ff00ff00ff", "0xffff0000ffff0000", "1234567890123", "-4095", "0x7fffffff0"]}
REAL = ["0", "-0", "1", "-1.5", "0.5", "2.5", "3.5", "1e10", "-2147483648", "2147483647", "4294967295", "1e19", "-1e30", "inf", "-inf", "nan", "0.99", "-0.99", "9223372036854775807"]
TWO_WHOLE = "add sub mul div_s div_u rem_s rem_u and or xor shl shr_s shr_u rotl rotr".split()
COMPARE_WHOLE = "eq ne lt_s lt_u gt_s gt_u le_s le_u ge_s ge_u".split()
TWO_REAL = "add sub mul div min max copysign".split()
COMPARE_REAL = "eq ne lt gt le ge".split()
ONE_REAL = "abs neg ceil floor trunc nearest sqrt".split()

class Maker:
    def __init__(self, seed):
        self.r = random.Random(seed)
        r = self.r
        self.functions = []
        for index in range(r.randint(2, 7)):
            self.functions.append(([r.choice(T) for _ in range(r.choice([0, 1, 2, 3, 5, 9]))], r.choice(T) if r.random() < .85 else None))
        self.globals = [r.choice(T) for _ in range(4)]
        self.safe = r.random() < .75        # few traps, so more of it is run
    def number(self, t):
        r = self.r
        if t in WHOLE: return f"({t}.const {r.choice(WHOLE[t]) if r.random() < .7 else r.randint(-2**31, 2**31 - 1) if t == 'i32' else r.randint(-2**63, 2**63 - 1)})"
        return f"({t}.const {r.choice(REAL) if r.random() < .7 else round(r.uniform(-1000, 1000), 3)})"
    def local(self, t):
        fits = [index for index, one in enumerate(self.locals) if one == t]
        return self.r.choice(fits) if fits else None
    def address(self, depth):
        return f"(i32.and {self.value('i32', depth + 1)} (i32.const 0xfff8))" if self.safe or self.r.random() < .9 else self.value("i32", depth + 1)
    def offset(self): return self.r.choice(["", "", "offset=1", "offset=8", "offset=12", "offset=100", "offset=255", "offset=4097", "offset=40000", "offset=65532" if not self.safe else "offset=16", "offset=20000000" if self.r.random() < .05 else "offset=24"])
    def plainly(self, t, text): # not which NaN it is
        return text if t in WHOLE else f"(call $plain_{t} {text})"
    def value(self, t, depth=0):
        r = self.r
        self.left -= 1
        if depth > 5 or self.left < 0 or r.random() < .22:
            place = self.local(t)
            return f"(local.get {place})" if place is not None and r.random() < .75 else self.number(t)
        v = lambda kind: self.value(kind, depth + 1)
        k = r.random()
        if k < .05: return f"(select {v(t)} {v(t)} {v('i32')})"
        if k < .09 and self.local(t) is not None: return f"(local.tee {self.local(t)} {v(t)})"
        if k < .13: return f"(if (result {t}) {v('i32')} (then {self.lines(depth + 2, 1)} {v(t)}) (else {v(t)}))"
        if k < .16: return f"(block (result {t}) {self.lines(depth + 2, 2)} {v(t)})"
        if k < .19:
            self.depths.append(t)
            text = f"(block $v{len(self.depths)} (result {t}) (br_if $v{len(self.depths)} {v(t)} {v('i32')}))"
            self.depths.pop()
            return text
        if k < .22:
            fits = [index for index, one in enumerate(self.globals) if one == t]
            if fits: return f"(global.get $g{r.choice(fits)})"
        if k < .27:
            fits = [index for index, (takes, gives) in enumerate(self.functions) if gives == t]
            if fits:
                aim = r.choice(fits)
                if r.random() < .7: return f"(call $f{aim} {' '.join(v(one) for one in self.functions[aim][0])})"
                index = f"(i32.const {aim})" if self.safe or r.random() < .7 else v("i32")
                return f"(call_indirect (type $t{aim}) {' '.join(v(one) for one in self.functions[aim][0])} {index})"
        if k < .40:
            if t == "i32": return f"(i32.{r.choice(['load', 'load8_s', 'load8_u', 'load16_s', 'load16_u'])} {self.offset()} {self.address(depth)})"
            if t == "i64": return f"(i64.{r.choice(['load', 'load8_s', 'load8_u', 'load16_s', 'load16_u', 'load32_s', 'load32_u'])} {self.offset()} {self.address(depth)})"
            return f"({t}.load {self.offset()} {self.address(depth)})"
        if t in WHOLE:
            if k < .75:
                op = r.choice(TWO_WHOLE)
                right = v(t)
                if self.safe and op[:3] in ("div", "rem"): right = f"({t}.or (({t}.and) {right} ({t}.const 0x7fff)) ({t}.const 1))".replace(f"(({t}.and)", f"({t}.and")
                return f"({t}.{op} {v(t)} {right})"
            k = r.random()
            if t == "i32":
                if k < .35: one = r.choice(["i32", "i64"]); return f"({one}.{r.choice(COMPARE_WHOLE)} {v(one)} {v(one)})"
                if k < .55: one = r.choice(["f32", "f64"]); return f"({one}.{r.choice(COMPARE_REAL)} {v(one)} {v(one)})"
                if k < .65: one = r.choice(["i32", "i64"]); return f"({one}.eqz {v(one)})"
                if k < .72: return f"(i32.wrap_i64 {v('i64')})"
                if k < .77: return f"(i32.reinterpret_f32 {self.plainly('f32', v('f32'))})"
            else:
                if k < .3: return f"(i64.extend_i32_{r.choice('su')} {v('i32')})"
                if k < .37: return f"(i64.reinterpret_f64 {self.plainly('f64', v('f64'))})"
                if k < .45: return f"(i64.extend32_s {v('i64')})"
            if k < .87: return f"({t}.{r.choice(['clz', 'ctz', 'popcnt', 'extend8_s', 'extend16_s'])} {v(t)})"
            one = r.choice(["f32", "f64"])
            return f"({t}.trunc_{'sat_' if self.safe or r.random() < .8 else ''}{one}_{r.choice('su')} {v(one)})"
        if k < .72: op = r.choice(TWO_REAL); return f"({t}.{op} {v(t)} {self.plainly(t, v(t)) if op == 'copysign' else v(t)})"
        if k < .86: return f"({t}.{r.choice(ONE_REAL)} {v(t)})"
        if k < .94: one = r.choice(["i32", "i64"]); return f"({t}.convert_{one}_{r.choice('su')} {v(one)})"
        if t == "f32": return f"(f32.demote_f64 {v('f64')})" if r.random() < .5 else f"(f32.reinterpret_i32 {v('i32')})"
        return f"(f64.promote_f32 {v('f32')})" if r.random() < .5 else f"(f64.reinterpret_i64 {v('i64')})"
    def lines(self, depth, most):
        return " ".join(self.line(depth) for _ in range(self.r.randint(0, most))) if depth < 6 and self.left > 0 else ""
    def line(self, depth):
        r, k = self.r, self.r.random()
        v = lambda kind: self.value(kind, depth + 1)
        if depth > 5 or k < .30:
            t = r.choice(T); place = self.local(t)
            if place is not None: return f"(local.set {place} {v(t)})"
            if depth > 5: return ""
        if k < .46:
            t = r.choice(T)
            text = self.plainly(t, v(t))
            op = r.choice(["store", "store8", "store16"] if t == "i32" else ["store", "store8", "store16", "store32"] if t == "i64" else ["store"])
            return f"({t}.{op} {self.offset()} {self.address(depth)} {text})"
        if k < .52: g = r.randrange(4); return f"(global.set $g{g} {self.plainly(self.globals[g], v(self.globals[g]))})"
        if k < .62: return f"(if {v('i32')} (then {self.lines(depth + 1, 3)}) (else {self.lines(depth + 1, 3)}))"
        if k < .78:
            name = f"$l{self.next_label()}"
            return f"(block {name}o (loop {name} (global.set $fuel (i32.sub (global.get $fuel) (i32.const 1))) (br_if {name}o (i32.lt_s (global.get $fuel) (i32.const 0))) {self.lines(depth + 1, 5)} (br_if {name} {v('i32')}) {self.lines(depth + 1, 1)}))"
        if k < .84:
            name, ways = self.next_label(), r.randint(1, 5)
            text = f"(br_table {' '.join(f'$s{name}_{r.randrange(ways)}' for _ in range(r.randint(1, 7)))} {v('i32')})"
            for way in range(ways): text = f"(block $s{name}_{way} {text}) {self.lines(depth + 1, 2)}"
            # the last one is outside of all, so what comes after it is run by everybody
            return text
        if k < .88: name = self.next_label(); return f"(block $b{name} {self.lines(depth + 1, 2)} (br_if $b{name} {v('i32')}) {self.lines(depth + 1, 3)})"
        if k < .90: return f"(memory.fill (i32.and {v('i32')} (i32.const 0xfff)) {v('i32')} (i32.and {v('i32')} (i32.const 0xff)))"
        if k < .92: return f"(memory.copy (i32.and {v('i32')} (i32.const 0xfff)) (i32.and {v('i32')} (i32.const 0xfff)) (i32.and {v('i32')} (i32.const 0xff)))"
        if k < .93: return f"(drop (memory.grow (i32.and {v('i32')} (i32.const 1))))"
        if k < .95: return f"(call $host {v('i32')} {self.plainly('f64', v('f64'))})"
        if k < .96: return f"(drop (i32.add (memory.size) (call $back {v('i32')})))"
        return f"(drop {v(r.choice(T))})"
    def next_label(self): self.labels += 1; return self.labels
    def program(self):
        r, out = self.r, ["(module (import \"e\" \"host\" (func $host (param i32 f64))) (import \"e\" \"back\" (func $back (param i32) (result i32))) (memory (export \"memory\") 2 6) (global $fuel (export \"fuel\") (mut i32) (i32.const 0))"]
        for t in ("f32", "f64"): out.append(f"(func $plain_{t} (param {t}) (result {t}) (if (result {t}) ({t}.eq (local.get 0) (local.get 0)) (then (local.get 0)) (else ({t}.const nan))))")
        for index, t in enumerate(self.globals): out.append(f"(global $g{index} (export \"g{index}\") (mut {t}) {self.number(t)})")
        out.append(f"(table {len(self.functions) + 1} funcref) (elem (i32.const 0) {' '.join(f'$f{index}' for index in range(len(self.functions)))})")
        for index, (takes, gives) in enumerate(self.functions):
            self.locals, self.labels, self.depths, self.left = takes + [r.choice(T) for _ in range(r.choice([0, 2, 6, 12, 30]))], 0, [], r.choice([100, 400, 1500])
            shape = f"{'(param ' + ' '.join(takes) + ')' if takes else ''} {'(result ' + gives + ')' if gives else ''}"
            out.append(f"(type $t{index} (func {shape}))")
            out.append(f"(func $f{index} (export \"f{index}\") {shape} {'(local ' + ' '.join(self.locals[len(takes):]) + ')' if len(self.locals) > len(takes) else ''}")
            out.append(f"(global.set $fuel (i32.sub (global.get $fuel) (i32.const 3))) (if (i32.lt_s (global.get $fuel) (i32.const 0)) (then {'(return ' + self.number(gives) + ')' if gives else '(return)'}))")
            for _ in range(r.randint(1, 9)): out.append(self.line(0))
            out.append((self.value(gives) if gives else "") + ")")
        return "\n".join(out) + ")\n"

kinds = [name for name in ("hot1", "hot2", "hot5", "fast") if os.path.exists(f"{folder}/{name}")]
def run(kind, files):
    done = subprocess.run([f"{folder}/{kind}", f"{folder}/page.js", "Tests/Wasm/random.js", *files], capture_output=True, timeout=600)
    return done.stdout + (b"" if done.returncode == 0 else b"exit %d " % done.returncode + done.stderr[:1500])
def some(seeds):
    files = []
    for seed in seeds:
        path = f"{folder}/random/{seed}"
        with open(path + ".wat", "w") as file: file.write(Maker(seed).program())
        made = subprocess.run(["wat2wasm", path + ".wat", "-o", path + ".wasm"], capture_output=True)
        if made.returncode: print(seed, "is no program:", made.stderr[:300].decode()); continue
        files.append(path + ".wasm")
    right, wrong = run("plain", files), []
    traps = right.count(b"RuntimeError") + right.count(b"RangeError")
    calls = right.count(b"\n")
    if any(run(kind, files) != right for kind in kinds):
        for path in files:
            is_right = run("plain", [path])
            bad = [kind for kind in kinds if run(kind, [path]) != is_right]
            if bad: wrong.append((path, bad))
        if not wrong: wrong.append((files[0], ["only together"]))
    kept = {path for path, _ in wrong}
    for path in files:
        if path not in kept: os.unlink(path); os.unlink(path[:-4] + "wat")
    return wrong, traps, calls
with ThreadPoolExecutor(8) as pool: results = list(pool.map(some, [range(at, min(at + 25, first + count)) for at in range(first, first + count, 25)]))
wrong = [one for some_, _, _ in results for one in some_]
for path, bad in wrong[:20]: print("different:", path, *bad)
print(f"{count} programs from {first} on, {sum(r[2] for r in results)} calls, {sum(r[1] for r in results)} of them ended by a trap: {len(wrong)} different")
sys.exit(1 if wrong else 0)
