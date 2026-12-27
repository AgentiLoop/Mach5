#!/usr/bin/env python3
"""Makes a program that fuzz.py has kept smaller, as long as machine code still does something else: reduce.py FOLDER KIND FILE.wat"""
import re, subprocess, sys, time
folder, kind, path = sys.argv[1:4]
def parse(text):
    stack = [[]]
    for word in re.findall(r'"[^"]*"|[()]|[^\s()"]+', text):
        if word == "(": stack.append([])
        elif word == ")": done = stack.pop(); stack[-1].append(done)
        else: stack[-1].append(word)
    return stack[0][0]
def write(one, top=False): return one if isinstance(one, str) else "(" + ("\n" if top else " ").join(write(each) for each in one if each != []) + ")"
def text(tree):
    out = "(module\n" + "\n".join(write(one) for one in tree[1:]) + ")\n"
    return re.sub(r"\(type (\$t\d+)\s*\(func", r"(type \1 (func", out)
def run(which, name):
    try: done = subprocess.run([f"{folder}/{which}", f"{folder}/page.js", "Tests/Wasm/random.js", name], capture_output=True, timeout=20)
    except subprocess.TimeoutExpired: return b"time"
    return done.stdout + (b"exit" if done.returncode else b"")
def fails(tree):
    with open(f"{folder}/small.wat", "w") as file: file.write(text(tree))
    if subprocess.run(["wat2wasm", f"{folder}/small.wat", "-o", f"{folder}/small.wasm"], capture_output=True).returncode: return False
    right = run("plain", f"{folder}/small.wasm")
    return right != b"time" and b"exit" not in right and run(kind, f"{folder}/small.wasm") != right
tree = parse(open(path).read())
assert fails(tree), "it is the same"
end = time.time() + 240
changed = True
while changed and time.time() < end:
    changed = False
    def nodes(one, depth=0):
        for index in range(1, len(one)):
            if isinstance(one[index], list) and one[index] and one[index][0] not in ("type", "param", "result", "local", "export", "import", "memory", "global", "then", "else"): yield one, index
            if isinstance(one[index], list) and one[index]: yield from nodes(one[index], depth + 1)
    todo = sorted(nodes(tree), key=lambda each: -len(write(each[0][each[1]])))
    for parent, index in todo:
        if time.time() > end: break
        before = parent[index]
        if len(write(before)) < 16: continue
        options = [[]] + [["%s.const" % t, "1"] for t in ("i32", "i64", "f32", "f64")] + [each for each in before if isinstance(each, list) and each and each[0] not in ("then", "else", "result")]
        for each in options:
            if each == before or len(write(each)) >= len(write(before)): continue
            parent[index] = each
            if fails(tree): changed = True; break
            parent[index] = before
        if changed and parent[index] is not before: break
fails(tree)
print(text(tree))
