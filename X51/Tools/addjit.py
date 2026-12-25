#!/usr/bin/env python3
"""Adds X51's JIT to QuickJS without touching QuickJS's files.

    addjit.py QUICKJS OUTPUT        makes OUTPUT/quickjs.c and OUTPUT/JitCases.h from QUICKJS/quickjs.c
    addjit.py QUICKJS --check       only says what would happen
    addjit.py QUICKJS --accept      notes that Jit.c fits this QuickJS (Web/Jit/Known), after its tests have passed

QuickJS keeps running every script. The copy has six small hooks, by which a function that is busy goes on in
machine code (Web/Jit/Jit.c) and comes back to the interpreter, at any instruction, for what that does not know.

What most instructions do is not written a second time: this cuts each one out of the interpreter's own source
and makes a function of it (JitCases.h), which the machine code calls. So they are always those of the QuickJS at
hand, new ones too. Jit.c has ways of its own for the frequent ones. Those were written for the source noted in
Web/Jit/Known; where QuickJS's has changed since, they are left out, and the function cut out is used.
"""
import hashlib
import os
import re
import sys

JIT_FOLDER = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "Web", "Jit")
INTERPRETER = "static JSValue JS_CallInternal(JSContext *caller_ctx,"


class DoesNotFit(Exception):
    pass


def replace_once(text, old, new, what):
    if text.count(old) != 1:
        raise DoesNotFit(f"{what}: its place is there {text.count(old)} times")
    return text.replace(old, new)


def end_of_block(text, start):
    """Where the function ends that begins at `start`: at the first line that is only a brace."""
    end = text.find("\n}\n", start)
    if end < 0:
        raise DoesNotFit("a function without an end")
    return end + 3


def function_text(text, name):
    for match in re.finditer(r"^[a-zA-Z_][^\n;(]*[ *]" + re.escape(name) + r"\(", text, re.M):
        brace, semicolon = text.find("{", match.start()), text.find(";", match.start())
        if 0 <= brace < semicolon:
            return text[match.start():end_of_block(text, match.start())]
    raise DoesNotFit(f"there is no function {name}")


def without_comments(text):
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.S)
    return re.sub(r"//[^\n]*", " ", text)


def fingerprint(text):
    return hashlib.sha256("".join(without_comments(text).split()).encode()).hexdigest()[:16]


# MARK: The hooks

def add_hooks(source):
    source = replace_once(source, "} JSFunctionBytecode;", "    int32_t jit_heat;\n    uint8_t jit_is_short;\n    struct JitCode *jit;\n} JSFunctionBytecode;", "a function's machine code")
    source = replace_once(source, INTERPRETER, '#include "JitHook.h"\n' + INTERPRETER, "the interpreter's beginning")
    source = replace_once(source, "static void free_function_bytecode(JSRuntime *rt, JSFunctionBytecode *b)\n{\n    int i;\n",
                          "static void jitForget(JSRuntime *rt, JSFunctionBytecode *b);\n"
                          "static void free_function_bytecode(JSRuntime *rt, JSFunctionBytecode *b)\n{\n    int i;\n\n    jitForget(rt, b);\n", "the end of a function")
    start = source.index(INTERPRETER)
    end = end_of_block(source, start)
    body = replace_once(source[start:end], "\n restart:\n", "\n    JIT_HOOK();\n restart:\n", "where a function begins")
    body, jumps = re.subn(r"(if \(unlikely\(js_poll_interrupts\(ctx\)\)\)\s*goto exception;)", r"\1 JIT_HOOK();", body)
    if jumps < 7:
        raise DoesNotFit(f"jumps: {jumps} found, not 7 or more")
    return source[:start] + body + source[end:] + '\n#include "Jit.c"\n'


# MARK: The instructions

def opcode_formats(folder):
    formats = {}
    with open(os.path.join(folder, "quickjs-opcode.h")) as file:
        for name, form in re.findall(r"^DEF\(\s*(\w+),\s*\d+,\s*\d+,\s*\d+,\s*(\w+)\)", file.read(), re.M):
            formats["OP_" + name] = form
    if len(formats) < 200:
        raise DoesNotFit("the list of instructions looks different")
    return formats


def cut_cases(source):
    """The interpreter's cases: [(names, text)], and the macros defined among them."""
    start = source.index(INTERPRETER)
    body = source[start:end_of_block(source, start)]
    begin, end = body.find("SWITCH(pc) {\n"), body.find("\n exception:\n")
    if begin < 0 or end < 0:
        raise DoesNotFit("the interpreter looks different")
    lines, macros, cases = body[begin:end].split("\n")[1:], [], []
    names, text, is_fresh, index = [], [], True, 0
    label = re.compile(r"\s*(?:CASE\((OP_\w+)\):|OP_CMP\((OP_\w+),|DEFAULT:)")
    while index < len(lines):
        line = lines[index]
        if line.startswith("#define"):
            macro = [line]
            while macro[-1].endswith("\\"):
                index += 1
                macro.append(lines[index])
            macros.append("\n".join(macro))
            index += 1
            continue
        match = label.match(line)
        if match and not is_fresh:
            cases.append((names, "\n".join(text)))
            names, text, is_fresh = [], [], True
        if match:
            names.append(match.group(1) or match.group(2) or "DEFAULT")
        text.append(line)
        if without_comments(line).strip() and not (match and line.rstrip().endswith(":")):
            is_fresh = False
        index += 1
    # The last one ends with the braces of the switch and the loop.
    cases.append((names, re.sub(r"\n\s*\}\s*\}\s*$", "", "\n".join(text))))
    if len(cases) < 150:
        raise DoesNotFit(f"only {len(cases)} instructions could be told apart")
    return cases, macros


def join_cases(cases):
    """Cases that jump into one another go into one function."""
    labels, parent = {}, list(range(len(cases)))

    def root(index):
        while parent[index] != index:
            index = parent[index]
        return index

    for index, (_, text) in enumerate(cases):
        for name in re.findall(r"^\s*(\w+):\s*$", without_comments(text), re.M):
            labels[name] = index
    leaving = set()
    for index, (_, text) in enumerate(cases):
        plain = without_comments(text)
        for name in re.findall(r"goto (\w+)", plain):
            if name in labels:
                parent[root(index)] = root(labels[name])
            elif name != "exception":
                leaving.add(index)              # out of the function: only the interpreter can do that
        if re.search(r"\bpc\s*=[^=]", plain):
            leaving.add(index)
    groups = {}
    for index in range(len(cases)):
        groups.setdefault(root(index), []).append(index)
    return [(members, any(member in leaving for member in members)) for members in groups.values()]


FUNCTION = """static no_inline int {name}(JitFrame *frame, JSValue *sp, uint8_t *pc, int opcode)
{{
    JSStackFrame *sf = frame->sf;
    JSContext *ctx = frame->ctx, *caller_ctx = frame->caller_ctx;
    JSRuntime *rt = frame->rt;
    JSFunctionBytecode *b = frame->b;
    JSObject *p = frame->function;
    JSValueConst func_obj = sf->cur_func, this_obj = frame->this_obj, new_target = frame->new_target;
    JSValueConst *argv = frame->argv;
    int argc = frame->argc, flags = frame->flags, i, call_argc;
    JSValue *var_buf = sf->var_buf, *arg_buf = sf->arg_buf, *stack_buf = frame->stack, *call_argv, ret_val, *pval;
    JSVarRef **var_refs = p->u.func.var_refs;
    pc++;
    switch (opcode) {{
{text}
    default: abort();
    }}
 jit_done:
    return 0;
 exception:
    frame->sp = sp;
    frame->pc = pc;
    return -1;
}}
"""


def write_cases(cases, macros, formats, known, knows_all, knows_calls):
    out = ["// Made by Tools/addjit.py from QuickJS's quickjs.c: what its instructions do, one function for each.",
           f"#define JIT_KNOWS_QUICKJS {int(knows_all)}", f"#define JIT_KNOWS_CALLS {int(knows_calls)}",
           "#undef SWITCH", "#undef CASE", "#undef DEFAULT", "#undef BREAK", "#define CASE(op) case op", "#define DEFAULT default", "#define BREAK goto jit_done"]
    for macro in macros:
        name = re.match(r"#define (\w+)", macro).group(1)
        out += [f"#undef {name}", macro]
    table, interpreted = [], []
    for members, is_leaving in join_cases(cases):
        names = [name for member in members for name in cases[member][0]]
        usable = [name for name in names if name in formats and "label" not in formats[name]]
        if is_leaving or "DEFAULT" in names or not usable:
            interpreted += [name for name in names if name != "DEFAULT"]
            continue
        function = "jitDo_" + usable[0][3:]
        out.append(FUNCTION.format(name=function, text="\n".join(cases[member][1] for member in members)))
        table += [f"    [{name}] = {function}," for name in usable]
        interpreted += [name for name in names if name not in usable]
    out += ["static int (*const jitCases[256])(JitFrame *, JSValue *, uint8_t *, int) = {"] + table + ["};"]
    out += ["// Those whose source is still the one Jit.c was written for.", "static const uint8_t jitKnows[256] = {"] + [f"    [{name}] = 1," for name in sorted(known)] + ["};"]
    out += ["#undef CASE", "#undef DEFAULT", "#undef BREAK", ""]
    return "\n".join(out), len(table), interpreted


# MARK: What Jit.c was written for

# If one of these is another, nothing is translated. The second list is only about calling from machine code to machine code.
EVERYTHING = ["js_dup", "JS_FreeValueRT", "set_value", "js_poll_interrupts", "get_shape_prop", "find_own_property", "compute_stack_size", "JS_ToBoolFree", "typed_array_is_immutable"]
CALLS = ["close_var_refs", "js_check_stack_overflow", "js_call_c_function"]
JUMPS = ["OP_goto", "OP_goto8", "OP_goto16", "OP_if_true", "OP_if_false", "OP_if_true8", "OP_if_false8", "OP_catch", "OP_return", "OP_return_undef"]


def fingerprints(source, cases, macros):
    prints = {name: fingerprint(function_text(source, name)) for name in EVERYTHING + CALLS}
    start = source.index(INTERPRETER)
    body = source[start:end_of_block(source, start)]
    prints["interpreter-begin"] = fingerprint(body[:body.index("SWITCH(pc) {\n")])
    prints["interpreter-end"] = fingerprint(body[body.index("\n exception:\n"):])
    for names, text in cases:
        for name in names:
            if name != "DEFAULT":
                prints[name] = fingerprint(text + ("".join(macros) if "OP_CMP(" in text else ""))
    return prints


def read_known():
    path = os.path.join(JIT_FOLDER, "Known")
    if not os.path.exists(path):
        return {}
    with open(path) as file:
        return dict(line.split() for line in file if line.strip() and not line.startswith("#"))


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    folder, output = sys.argv[1:]
    with open(os.path.join(folder, "quickjs.c")) as file:
        source = file.read()
    try:
        cases, macros = cut_cases(source)
        formats = opcode_formats(folder)
        prints = fingerprints(source, cases, macros)
        hooked = add_hooks(source)
    except DoesNotFit as problem:
        # Scripts must run in any case: QuickJS alone, then.
        print(f"addjit: this QuickJS does not take the JIT ({problem}). It is used without.", file=sys.stderr)
        if output in ("--check", "--accept"):
            sys.exit(1)
        os.makedirs(output, exist_ok=True)
        with open(os.path.join(output, "quickjs.c"), "w") as file:
            file.write(source)
        return
    fast = set()
    for name in ("Jit.c", "Arm64.h"):
        with open(os.path.join(JIT_FOLDER, name)) as file:
            fast |= set(re.findall(r"\bOP_\w+", file.read())) & set(prints)
    wanted = sorted(fast | set(EVERYTHING + CALLS + JUMPS) | {"interpreter-begin", "interpreter-end"})
    if output == "--accept":
        with open(os.path.join(JIT_FOLDER, "Known"), "w") as file:
            file.write("# The source in QuickJS that Jit.c was written for (Tools/addjit.py --accept). Not to be edited.\n")
            file.writelines(f"{name} {prints[name]}\n" for name in wanted)
        print(f"addjit: {len(wanted)} places noted")
        return
    known = read_known()
    changed = [name for name in wanted if known.get(name) != prints[name]]
    knows_all = not set(changed) & set(EVERYTHING + JUMPS)
    knows_calls = not set(changed) & set(CALLS + ["interpreter-begin", "interpreter-end"])
    text, count, interpreted = write_cases(cases, macros, formats, fast - set(changed), knows_all, knows_calls)
    if changed:
        print("addjit: QuickJS has changed at " + ", ".join(changed), file=sys.stderr)
        print("addjit: " + ("nothing is translated until Jit.c has been looked at" if not knows_all else "the JIT's own ways for these are left out") + " (Tools/addjit.py)", file=sys.stderr)
    if output == "--check":
        print(f"addjit: {count} instructions by QuickJS's own source, {len(fast) - len(set(changed) & fast)} of them with a fast way too; "
              f"left to the interpreter: {', '.join(name[3:] for name in interpreted)}")
        sys.exit(1 if changed else 0)
    os.makedirs(output, exist_ok=True)
    for name, contents in (("quickjs.c", hooked), ("JitCases.h", text)):
        with open(os.path.join(output, name), "w") as file:
            file.write(contents)


main()
