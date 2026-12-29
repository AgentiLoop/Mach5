#!/usr/bin/env python3
"""Adds X51's JIT to QuickJS without touching QuickJS's files.

    addjit.py QUICKJS OUTPUT        makes OUTPUT/quickjs.c and OUTPUT/JitCases.h from QUICKJS/quickjs.c
    addjit.py QUICKJS --check       only says what would happen

QuickJS keeps running every script. The copy has a few small hooks, by which a function that is busy goes on in
machine code (Web/Jit/Jit.c) and comes back to the interpreter, at any instruction, for what that does not know.

What most instructions do is not written a second time: this cuts each one out of the interpreter's own source
and makes a function of it (JitCases.h), which the machine code calls. So they are always those of the QuickJS at
hand. Jit.c has ways of its own for the frequent ones, written for a certain source. Web/Jit/Known has what has
been learned about them: for which source each is right, and for which it is wrong. Where QuickJS has a source
that is not in there, learnjit.py finds out by trying; until then the function cut out is used.
"""
import hashlib
import os
import re
import subprocess
import sys
import tempfile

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


def struct_text(text, name):
    match = re.search(r"^(?:typedef )?struct " + name + r" \{\n.*?^\}[^\n]*;", text, re.M | re.S)
    if not match:
        raise DoesNotFit(f"there is no struct {name}")
    return match.group()


def fingerprint(text):
    return hashlib.sha256("".join(without_comments(text).split()).encode()).hexdigest()[:16]


# MARK: The hooks

NEXT_ELEMENT = """
// Whether this element of an Array is the first that is not there yet, and nothing speaks against it.
static inline bool jitIsNext(JSValueConst list, int64_t index, int flags)
{
    const JSObject *p = JS_VALUE_GET_TAG(list) == JS_TAG_OBJECT ? JS_VALUE_GET_OBJ(list) : NULL;
    return p && p->class_id == JS_CLASS_ARRAY && p->fast_array && p->extensible && (flags & ~JS_PROP_THROW) == JS_PROP_C_W_E && index == p->u.array.count;
}
// A text in an Array: without another reference.
static inline bool jitJoinsText(JSValueConst list, int64_t index, JSValue *text)
{
    const JSObject *p = JS_VALUE_GET_OBJ(list);
    if (p->class_id != JS_CLASS_ARRAY || !p->fast_array || index >= p->u.array.count || JS_VALUE_GET_TAG(p->u.array.u.values[index]) != JS_TAG_STRING) return false;
    *text = p->u.array.u.values[index];
    return true;
}
"""


def mend(source):
    """A module that is read (JS_ReadObject) and cannot get another it wants is freed, and those that want it must not go on pointing to it, as when it is compiled."""
    text = function_text(source, "JS_ReadModule")
    source = replace_once(source, text, replace_once(text, "        js_free_module_def(ctx, m);\n", "        js_unresolve_modules(ctx, m);\n        js_free_module_def(ctx, m);\n", "where reading a module fails"), "how a module is read")
    return source + "\nconst int quickjsReadsModules = 1;\n"


def add_hooks(source):
    source = replace_once(source, "} JSFunctionBytecode;", "    int32_t jit_heat;\n    uint8_t jit_is_short;\n    struct JitCode *jit;\n    void *jit_call, *jit_core;\n    uint8_t jit_core_method, jit_keeps_arguments, jit_has_rest, jit_not_whole, jit_is_accessor, jit_is_loop;\n} JSFunctionBytecode;", "a function's machine code")
    source = replace_once(source, "\nvoid JS_RunGC(JSRuntime *rt)\n{\n", "\nvoid JS_RunGC(JSRuntime *rt)\n{\n    if (rt->jit_iterator || rt->jit_held || rt->jit_spare || rt->jit_characters || rt->jit_loops)\n        jitDropKept(rt);\n", "the garbage collection")
    text = function_text(source, "js_trigger_gc")
    source = replace_once(source, text, replace_once(text, "        JS_RunGC(rt);\n", "        rt->jit_goes_on = 1;\n        JS_RunGC(rt);\n        rt->jit_goes_on = 0;\n", "when memory has grown"), "when memory has grown")
    # What the machine code remembers of objects' shapes is forgotten when it is no longer so.
    source = replace_once(source, "struct JSRuntime {\n", "struct JSRuntime {\n    struct JitCode *jit_codes, *jit_dead;\n    struct JitWatchers *jit_watchers;\n    struct JSObject *jit_iterator;\n    struct JSShape **jit_held;\n    struct JitSpare *jit_spare;\n    struct JitLoop *jit_loops;\n    struct JSString **jit_characters;\n    uint8_t jit_goes_on;\n    uint32_t jit_drops, jit_turn;\n    uint8_t jit_only_made, jit_lost;\n", "the runtime")
    source = replace_once(source, "\nstatic int add_shape_property(JSContext *ctx, JSShape **psh,\n                              JSObject *p, JSAtom atom, int prop_flags);\n",
                          "\nstatic void jitObjectChanges(JSRuntime *rt, JSObject *p);\nstatic void jitForgetShape(JSRuntime *rt, JSShape *sh);\nstatic void jitDropKept(JSRuntime *rt);\n"
                          "static int add_fast_array_element(JSContext *ctx, JSObject *p, JSValue val, int flags);\nstatic inline bool jitIsNext(JSValueConst list, int64_t index, int flags);\n"
                          "static int add_shape_property(JSContext *ctx, JSShape **psh,\n                              JSObject *p, JSAtom atom, int prop_flags);\n", "the shapes")
    source = replace_once(source, "    int deleted_prop_count;\n", "    int deleted_prop_count;\n    uint8_t jit_watched;\n", "a shape")
    source = replace_once(source, "    sh->is_hashed = false;\n    sh->prop_hash_seed = rt->prop_hash_seed;\n", "    sh->is_hashed = false;\n    sh->jit_watched = 0;\n    sh->prop_hash_seed = rt->prop_hash_seed;\n", "a new shape")
    source = replace_once(source, "    uint8_t is_HTMLDDA : 1;", "    uint8_t jit_in_chain : 2;\n    uint8_t is_HTMLDDA : 1;", "an object")
    source = replace_once(source, "    p->is_prototype = 0;\n", "    p->is_prototype = 0;\n    p->jit_in_chain = 0;\n", "a new object")
    # The last arena of a size stays when it is empty: it is wanted again at once.
    source = replace_once(source, "        if (unlikely(ar->n_used_blocks == 0)) {\n", "        if (unlikely(ar->n_used_blocks == 0) && ar->link.next != ar->link.prev) {\n", "an empty arena")
    text = function_text(source, "add_fast_array_element")
    source = replace_once(source, text, NEXT_ELEMENT[1:] + "\n" + text, "a new element")
    changes = "    if (unlikely(p->jit_in_chain || p->shape->jit_watched)) jitObjectChanges(ctx->rt, p);\n"
    source = replace_once(source, "    sh = p->shape;\n    if (sh->is_hashed) {\n        if (JS_REF_COUNT(sh) != 1) {\n", changes + "    sh = p->shape;\n    if (sh->is_hashed) {\n        if (JS_REF_COUNT(sh) != 1) {\n", "where a shape changes")
    source = replace_once(source, "    sh = p->shape;\n    if (sh->is_hashed) {\n        /* try to find an existing shape */\n", changes + "    sh = p->shape;\n    if (sh->is_hashed) {\n        /* try to find an existing shape */\n", "where an object gets a property")
    # A function that is made when it is first asked for changes nothing that is remembered.
    source = replace_once(source, "    if (js_shape_prepare_update(ctx, p, &prs))\n        return -1;\n\n    realm = js_autoinit_get_realm(pr);\n",
                          "    ctx->rt->jit_only_made = 1;\n    int jit_failed = js_shape_prepare_update(ctx, p, &prs);\n    ctx->rt->jit_only_made = 0;\n    if (jit_failed)\n        return -1;\n\n    realm = js_autoinit_get_realm(pr);\n", "where a function is made")
    source = replace_once(source, "    if (sh->is_hashed)\n        js_shape_hash_unlink(rt, sh);\n    if (sh->proto != NULL) {\n", "    if (sh->jit_watched)\n        jitForgetShape(rt, sh);\n    if (sh->is_hashed)\n        js_shape_hash_unlink(rt, sh);\n    if (sh->proto != NULL) {\n", "the end of a shape")
    source = replace_once(source, INTERPRETER, '#include "JitHook.h"\n' + INTERPRETER, "the interpreter's beginning")
    source = replace_once(source, "static void free_function_bytecode(JSRuntime *rt, JSFunctionBytecode *b)\n{\n    int i;\n",
                          "static void jitForget(JSRuntime *rt, JSFunctionBytecode *b);\n"
                          "static void free_function_bytecode(JSRuntime *rt, JSFunctionBytecode *b)\n{\n    int i;\n\n    jitForget(rt, b);\n", "the end of a function")
    source = replace_once(source, "    return JS_CallInternal(ctx, func_obj, this_obj, JS_UNDEFINED,\n                           argc, argv, JS_CALL_FLAG_COPY_ARGV);", "    JIT_CALL_HERE();\n    return JS_CallInternal(ctx, func_obj, this_obj, JS_UNDEFINED,\n                           argc, argv, JS_CALL_FLAG_COPY_ARGV);", "where QuickJS calls a function")
    source = replace_once(source, "    if (psc->has_method) {\n        argv[0] = ap->val;\n        argv[1] = bp->val;\n        res = JS_Call(ctx, psc->method, JS_UNDEFINED, 2, argv);\n",
                          "    if (psc->has_method) {\n        argv[0] = ap->val;\n        argv[1] = bp->val;\n        if (!jitDifference(psc->method, argv, &res))\n            res = JS_Call(ctx, psc->method, JS_UNDEFINED, 2, argv);\n", "what sort compares with")
    source = replace_once(source, "\nstatic JSValue js_array_sort(JSContext *ctx, JSValueConst this_val,\n                             int argc, JSValueConst *argv)\n{\n",
                          "\n#include \"JitSort.h\"\nstatic JSValue js_array_sort(JSContext *ctx, JSValueConst this_val,\n                             int argc, JSValueConst *argv)\n{\n", "sort")
    text = function_text(source, "js_array_sort")
    source = replace_once(source, text, replace_once(text, "    rqsort(array, pos, sizeof(*array), js_array_cmp_generic, &asc);\n", "    if (!asc.has_method || !jitSortNumbers(ctx, array, pos, asc.method))\n        rqsort(array, pos, sizeof(*array), js_array_cmp_generic, &asc);\n", "sort's order"), "sort")
    text = function_text(source, "js_array_every")
    source = replace_once(source, text, replace_once(text, "    for(k = 0; k < len; k++) {\n", "    for(k = 0; k < len; k++) {\n        if (!(k & 63)) {\n            k = jitEvery(ctx, obj, func, this_arg, k, len, special, ret, &n);\n            if (k < 0)\n                goto exception;\n            if (k & JIT_DECIDED) {\n                ret = special == special_every ? JS_FALSE : JS_TRUE;\n                goto done;\n            }\n            if (k >= len)\n                break;\n        }\n", "what every element is given to"), "map and its like")
    text = function_text(source, "js_array_reduce")
    source = replace_once(source, text, replace_once(text, "    for (; k < len; k++) {\n", "    for (; k < len; k++) {\n        if (!(k & 63) && !special) {\n            k = jitReduce(ctx, obj, func, k, len, &acc);\n            if (k < 0)\n                goto exception;\n            if (k >= len)\n                break;\n        }\n", "what reduce gives to its function"), "reduce")
    # The loops around what an array's methods call are not the script's: no error names them.
    text = function_text(source, "build_backtrace")
    source = replace_once(source, text, replace_once(text, "        p = JS_VALUE_GET_OBJ(sf->cur_func);\n        b = NULL;\n", "        p = JS_VALUE_GET_OBJ(sf->cur_func);\n        if (js_class_has_bytecode(p->class_id) && p->u.func.function_bytecode->jit_is_loop)\n            continue;\n        b = NULL;\n", "where an error was"), "where an error was")
    # Objects kept for the next ones are given back before memory is refused.
    source = replace_once(source, "\nvoid *js_calloc_rt(JSRuntime *rt, size_t count, size_t size)\n{\n", "\nstatic int jitDropSpares(JSRuntime *rt);\nvoid *js_calloc_rt(JSRuntime *rt, size_t count, size_t size)\n{\n", "memory")
    for name, wanted in ("js_malloc_rt", "size"), ("js_calloc_rt", "count, size"), ("js_realloc_rt", "ptr, size"):
        text = function_text(source, name)
        changed, refusals = re.subn(r"(s->malloc_limit - 1\)+\n\s*)return NULL;", r"\1return jitDropSpares(rt) ? " + name + "(rt, " + wanted + ") : NULL;", text)
        if refusals != 1:
            raise DoesNotFit("where memory is refused looks different")
        source = replace_once(source, text, changed, "memory")
    # What scripts do with text.
    text = function_text(source, "js_regexp_Symbol_replace")
    source = replace_once(source, text, '#include "JitText.h"\n' + replace_once(text, "    if (rp && rp->len == 0 && is_global", "    res = jitReplace(ctx, rx, str, rep, rp, is_global, fullUnicode);\n    if (JS_VALUE_GET_TAG(res) != JS_TAG_UNINITIALIZED)\n        goto done;\n    if (rp && rp->len == 0 && is_global", "replace"), "replace")
    text = function_text(source, "js_sub_string")
    source = replace_once(source, text, "static JSValue jitCharacter(JSContext *ctx, int character);\n" + replace_once(text, "    if (len > (JS_STRING_SLICE_LEN_MAX", "    if (len == 1 && string_get(p, start) < 256)\n        return jitCharacter(ctx, string_get(p, start));\n    if (len > (JS_STRING_SLICE_LEN_MAX", "a part of a text"), "a part of a text")
    text = function_text(source, "js_array_join")
    source = replace_once(source, text, replace_once(text, "        el = JS_GetPropertyUint32(ctx, obj, i);\n", "        if (!toLocaleString && jitJoinsText(obj, i, &el)) {\n            if (string_buffer_concat_value(b, el))\n                goto fail;\n            continue;\n        }\n        el = JS_GetPropertyUint32(ctx, obj, i);\n", "join"), "join")
    text = function_text(source, "map_find_record_hash")
    source = replace_once(source, text, replace_once(text, "    for(; mr != NULL; mr = mr->hash_next) {\n", "    if (tag == JS_TAG_INT) {\n        for(; mr != NULL; mr = mr->hash_next) {\n            uint32_t other = JS_VALUE_GET_TAG(mr->key);\n            if (other == JS_TAG_INT ? JS_VALUE_GET_INT(mr->key) == JS_VALUE_GET_INT(key)\n                                    : other == JS_TAG_FLOAT64 && JS_VALUE_GET_FLOAT64(mr->key) == JS_VALUE_GET_INT(key))\n                return mr;\n        }\n        return NULL;\n    }\n    if (tag == JS_TAG_OBJECT) {\n        for(; mr != NULL; mr = mr->hash_next) {\n            if (JS_VALUE_GET_TAG(mr->key) == JS_TAG_OBJECT && JS_VALUE_GET_PTR(mr->key) == JS_VALUE_GET_PTR(key))\n                return mr;\n        }\n        return NULL;\n    }\n    for(; mr != NULL; mr = mr->hash_next) {\n", "a map's keys"), "a map's keys")
    for name in "JS_DefinePropertyValueUint32", "JS_CreateDataPropertyUint32":
        text = function_text(source, name)
        flags = "flags" if "Define" in name else "flags | JS_PROP_C_W_E"
        source = replace_once(source, text, text.replace("\n{\n", "\n{\n    if (jitIsNext(this_obj, idx, " + flags + "))\n        return add_fast_array_element(ctx, JS_VALUE_GET_OBJ(this_obj), val, flags);\n", 1), "a new element")
    # Room for a getter or setter that is put into its caller, and what it is called with.
    source = replace_once(source, "    b->stack_size = stack_size;\n", "    b->stack_size = stack_size + 2;\n", "the size of a stack")
    text = function_text(source, "js_string_split")
    source = replace_once(source, text, replace_once(text, "    if (s == 0) {\n", "    if (lim == 0xffffffff && r == 1 && s > 0 && jitSplit(ctx, A, sp, rp))\n        goto done;\n    if (s == 0) {\n", "split"), "split")
    text = function_text(source, "js_array_join")
    source = replace_once(source, text, replace_once(text, "    string_buffer_init(ctx, b, 0);\n", "    if (!toLocaleString) {\n        JSValue whole = jitJoinAll(ctx, obj, n, p, c);\n        if (JS_VALUE_GET_TAG(whole) == JS_TAG_STRING) {\n            JS_FreeValue(ctx, sep);\n            JS_FreeValue(ctx, obj);\n            return whole;\n        }\n    }\n    string_buffer_init(ctx, b, 0);\n", "join"), "join")
    source = replace_once(source, "\nstatic JSValue js_array_join(", "\nstatic JSValue jitJoinAll(JSContext *ctx, JSValueConst list, int64_t count, JSString *between, int character);\nstatic JSValue js_array_join(", "join")
    source = replace_once(source, "\nstatic JSValue js_string_split(", "\nstatic bool jitSplit(JSContext *ctx, JSValueConst list, JSString *text, JSString *by);\nstatic JSValue js_string_split(", "split")
    for name in "JS_DefinePropertyValueInt64", "JS_DefinePropertyValueInt64Const":
        text = function_text(source, name)
        value = "js_dup(val)" if name.endswith("Const") else "val"
        source = replace_once(source, text, text.replace("\n{\n", "\n{\n    if (jitIsNext(this_obj, idx, flags))\n        return add_fast_array_element(ctx, JS_VALUE_GET_OBJ(this_obj), " + value + ", flags);\n", 1), "a new element")
    start = source.index(INTERPRETER)
    end = end_of_block(source, start)
    body = replace_once(source[start:end], "\n restart:\n", "\n    JIT_HOOK();\n restart:\n", "where a function begins")
    body = replace_once(body, "    b = p->u.func.function_bytecode;\n\n    if (unlikely(argc < b->arg_count", "    b = p->u.func.function_bytecode;\n    JIT_CALL_HOOK();\n\n    if (unlikely(argc < b->arg_count", "where a function is called")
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


def write_cases(cases, macros, formats, known, trusted, knows_all, knows_calls):
    out = ["// Made by Tools/addjit.py from QuickJS's quickjs.c: what its instructions do, one function for each.",
           f"#define JIT_KNOWS_QUICKJS {int(knows_all)}", f"#define JIT_KNOWS_CALLS {int(knows_calls)}",
           "#undef SWITCH", "#undef CASE", "#undef DEFAULT", "#undef BREAK", "#define CASE(op) case op", "#define DEFAULT default", "#define BREAK goto jit_done"]
    for macro in macros:
        name = re.match(r"#define (\w+)", macro).group(1)
        out += [f"#undef {name}", macro]
    table, interpreted = [], []
    for members, is_leaving in join_cases(cases):
        names = [name for member in members for name in cases[member][0]]
        usable = [name for name in names if name in trusted and "label" not in formats[name]]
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


# MARK: What has been learned

# If one of these has a source Jit.c is not right for, nothing is translated: it is what all of the machine code does itself.
EVERYTHING = ["js_dup", "JS_FreeValueRT", "set_value", "js_poll_interrupts", "get_shape_prop", "find_own_property", "compute_stack_size", "JS_ToBoolFree", "typed_array_is_immutable",
              "add_property", "add_shape_property", "js_shape_prepare_update", "js_clone_shape", "js_free_shape0", "js_dataview_getValue", "js_dataview_setValue", "js_uint32", "JS_AutoInitProperty"]
STRUCTS = ["JSMallocBlockHeader", "JSObject", "JSShape", "JSShapeProperty", "JSProperty", "JSVarRef", "JSStackFrame", "JSTypedArray", "JSArrayBuffer", "JSAsyncFunctionState", "JSFunctionBytecode"]
JUMPS = ["OP_goto", "OP_goto8", "OP_goto16", "OP_if_true", "OP_if_false", "OP_if_true8", "OP_if_false8", "OP_catch", "OP_return", "OP_return_undef",
         "OP_call", "OP_call0", "OP_call1", "OP_call2", "OP_call3", "OP_call_method", "OP_tail_call", "OP_tail_call_method"]
CORE = set(EVERYTHING + JUMPS) | {"struct-" + name for name in STRUCTS}
# This is only about calling from machine code to machine code.
CALLS = {"close_var_refs", "js_check_stack_overflow", "js_call_c_function", "interpreter-begin", "interpreter-end"}


def fingerprints(source, cases, macros):
    def of(find, name):
        try:
            return fingerprint(find(source, name))
        except DoesNotFit:
            return "missing"

    prints = {name: of(function_text, name) for name in EVERYTHING + sorted(CALLS) if not name.startswith("interpreter-")}
    prints.update({"struct-" + name: of(struct_text, name) for name in STRUCTS})
    start = source.index(INTERPRETER)
    body = source[start:end_of_block(source, start)]
    prints["interpreter-begin"] = fingerprint(body[:body.index("SWITCH(pc) {\n")])
    prints["interpreter-end"] = fingerprint(body[body.index("\n exception:\n"):])
    for names, text in cases:
        for name in names:
            if name != "DEFAULT":
                prints[name] = prints["case-" + name] = fingerprint(text + ("".join(macros) if "OP_CMP(" in text else ""))
    # They are right or wrong together: which one it was cannot be told.
    for name, members in (("core", CORE), ("calls", CALLS)):
        prints[name] = fingerprint(" ".join(member + "=" + prints.get(member, "missing") for member in sorted(members)))
    return prints


def jit_source():
    parts = []
    for name in ("Jit.c", "Arm64.h"):      # Sh4.h is for one game, and has tests of its own
        with open(os.path.join(JIT_FOLDER, name)) as file:
            parts.append(file.read())
    return parts


class Known:
    """Web/Jit/Known. Lines: "yes PLACE SOURCE", "no PLACE SOURCE STATE" (wrong with that state of the JIT and its tests;
    with another it is tried again), "reach PLACE WAYS" (so many ways a test has to go). A PLACE case-OP_... is the function cut out for an
    instruction; core and calls, which are only ever wrong, stand for all of CORE and CALLS."""

    def __init__(self, path=os.path.join(JIT_FOLDER, "Known")):
        self.path = path
        # Better tests are a reason to try again what was wrong, too.
        tests = []
        for name in ("each.js", "fuzz.py"):
            with open(os.path.join(JIT_FOLDER, "..", "..", "..", "Tests", "Jit", name)) as file:
                tests.append(file.read())
        self.jit = fingerprint("".join(jit_source() + tests))
        self.right, self.wrong, self.reach = set(), set(), {}
        if not os.path.exists(path):
            return
        with open(path) as file:
            for line in file:
                word = line.split()
                if not word or word[0] == "#":
                    continue
                if word[0] == "yes":
                    self.right.add((word[1], word[2]))
                elif word[0] == "no":
                    self.wrong.add((word[1], word[2], word[3]))
                elif word[0] == "reach":
                    self.reach[word[1]] = int(word[2])

    def is_right(self, name, source):
        return (name, source) in self.right

    def is_wrong(self, name, source):
        return (name, source, self.jit) in self.wrong

    def write(self):
        lines = [f"yes {name} {source}" for name, source in self.right] + [f"no {name} {source} {jit}" for name, source, jit in self.wrong if jit == self.jit]
        lines += [f"reach {name} {ways}" for name, ways in self.reach.items()]
        with open(self.path + ".part", "w") as file:
            file.write("# What Tools/learnjit.py has learned about QuickJS and the JIT. Not to be edited.\n" + "\n".join(sorted(lines)) + "\n")
        os.replace(self.path + ".part", self.path)


class QuickJS:
    """A folder with QuickJS, taken apart."""

    def __init__(self, folder):
        self.folder = folder
        with open(os.path.join(folder, "quickjs.c")) as file:
            self.source = file.read()
        self.cases, self.macros = cut_cases(self.source)
        self.formats = opcode_formats(folder)
        self.prints = fingerprints(self.source, self.cases, self.macros)
        self.hooked = add_hooks(self.source)
        jit, translator = jit_source()
        # Where depths are found an instruction is only named; that says nothing about what it does.
        translator = translator.replace(function_text(translator, "jitFindDepths"), "")
        self.fast = {name for name in re.findall(r"\bOP_\w+", jit + translator) if name in self.prints} - {"OP_nip_catch", "OP_set_name"}   # which it leaves alone, or only steps over
        self.cut = {name for name in self.prints if name.startswith("case-")}
        self.wanted = self.fast | CORE | CALLS | self.cut

    def unknown(self, known):
        """Places with a source nobody has tried yet. Without its core there is nothing to try."""
        if known.is_wrong("core", self.prints["core"]):
            return set()
        given_up = CALLS if known.is_wrong("calls", self.prints["calls"]) else set()
        return {name for name in self.wanted - given_up if not known.is_right(name, self.prints.get(name, "missing")) and not known.is_wrong(name, self.prints.get(name, "missing"))}

    def right(self, known):
        right = {name for name in self.wanted if known.is_right(name, self.prints.get(name, "missing"))}
        for name, members in (("core", CORE), ("calls", CALLS)):
            if known.is_wrong(name, self.prints[name]):
                right -= members
        return right

    def write(self, output, right):
        """The copy for a compiler, where the places in `right` are Jit.c's own. Returns whether scripts are translated."""
        os.makedirs(output, exist_ok=True)
        is_translated = CORE <= right
        text, count, interpreted = write_cases(self.cases, self.macros, self.formats, (self.fast & right) - CORE, {name[5:] for name in self.cut & right if name[5:] in self.formats}, is_translated, CALLS <= right)
        contents = self.hooked if is_translated else self.source
        try:
            contents = mend(contents)
        except DoesNotFit as problem:
            print(f"addjit: compiled modules are not kept ({problem})", file=sys.stderr)
        for name, contents in (("quickjs.c", contents), ("JitCases.h", text)):
            with open(os.path.join(output, name), "w") as file:
                file.write(contents)
        return is_translated, count, interpreted


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    folder, output = sys.argv[1:]
    is_check = output == "--check"
    try:
        quickjs = QuickJS(folder)
    except DoesNotFit as problem:
        # Scripts must run in any case: QuickJS alone, then.
        print(f"addjit: this QuickJS does not take the JIT ({problem}). It is used without.", file=sys.stderr)
        if is_check:
            sys.exit(1)
        os.makedirs(output, exist_ok=True)
        with open(os.path.join(folder, "quickjs.c")) as source, open(os.path.join(output, "quickjs.c"), "w") as file:
            file.write(source.read())
        return
    known = Known()
    places = quickjs.unknown(known)
    if places and not is_check:
        # Something the JIT has not met: find out now. Whatever comes of it, the build goes on.
        subprocess.call([sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), "learnjit.py"), folder])
        known = Known()
        places = quickjs.unknown(known)
    right = quickjs.right(known)
    left_out = sorted((quickjs.wanted - right) - places)
    if places:
        print("addjit: not tried yet: " + ", ".join(sorted(places)), file=sys.stderr)
    if left_out:
        print("addjit: Jit.c is not right for this QuickJS at " + ("its core" if not CORE <= right else ", ".join(left_out)), file=sys.stderr)
    if is_check:
        with tempfile.TemporaryDirectory() as scratch:
            is_translated, count, interpreted = quickjs.write(scratch, right)
        print(f"addjit: {count} instructions by QuickJS's own source, {len(quickjs.fast & right)} of {len(quickjs.fast)} fast ways"
              + ("" if is_translated else "; nothing is translated") + ("" if CALLS <= right else "; calls by QuickJS"))
        sys.exit(1 if places or left_out else 0)
    if not quickjs.write(output, right)[0]:
        print("addjit: scripts run without the JIT", file=sys.stderr)


if __name__ == "__main__":
    main()
