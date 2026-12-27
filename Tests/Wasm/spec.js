// The official tests (github.com/WebAssembly/testsuite), as wast2json has made them: how many are right in each file, and what is not.
const float = (bits, is64) => { const view = new DataView(new ArrayBuffer(8)); if (is64) { view.setBigUint64(0, BigInt(bits)); return view.getFloat64(0); } view.setUint32(0, Number(bits)); return view.getFloat32(0); };
const spectest = { print() {}, print_i32() {}, print_i64() {}, print_f32() {}, print_f64() {}, print_i32_f32() {}, print_f64_f64() {}, global_i32: 666, global_i64: 666n, global_f32: 666.6, global_f64: 666.6, table: new WebAssembly.Table({ initial: 10, maximum: 20, element: "anyfunc" }), memory: new WebAssembly.Memory({ initial: 1, maximum: 2 }) };
let all = 0, right = 0; const wrong = [];
for (const path of given) {
    const folder = path.replace(/[^/]*$/, ""), { commands } = JSON.parse(readText(path)), named = {}, registered = { spectest }; let last = null, count = 0, good = 0;
    const load = name => new WebAssembly.Instance(new WebAssembly.Module(readFile(folder + name)), registered);
    const refs = { externref: 0 }, toValue = ({ type, value }) => type === "i32" ? Number(value) | 0 : type === "i64" ? BigInt.asIntN(64, BigInt(value)) : type === "f32" ? float(value, false) : type === "f64" ? float(value, true) : type === "funcref" && value === "null" ? null : fail(type);
    const fail = what => { throw new Error("unknown here: " + what); };
    const act = action => { const from = action.module ? named[action.module] : last; if (!from) throw new Error("no module"); if (action.type === "get") return from.exports[action.field].value ?? from.exports[action.field]; return from.exports[action.field](...action.args.map(toValue)); };
    const same = (got, want) => { if (want.type === "either") return want.values.some(one => same(got, one)); if (/^nan/.test(want.value)) return typeof got === "number" && got !== got; if (want.type === "funcref" && want.value !== "null") return typeof got === "function"; return Object.is(got, toValue(want)); };
    for (const one of commands) {
        const check = is => { count++; if (is) good++; else if (wrong.length < 4000) wrong.push(path.replace(/.*\//, "") + ":" + one.line + " " + one.type); };
        const throws = (call, kinds) => { try { call(); return false; } catch (problem) { return kinds.includes(problem.name) || (kinds.includes("RangeError") && problem instanceof RangeError); } };
        try {
            if (one.type === "module") { last = null; last = load(one.filename); if (one.name) named[one.name] = last; }
            else if (one.type === "register") registered[one.as] = (one.name ? named[one.name] : last).exports;
            else if (one.type === "action") act(one.action);
            else if (one.type === "assert_return") { const got = act(one.action), want = one.expected; check(want.length > 1 ? want.every((each, index) => same(got[index], each)) : want.length ? same(got, want[0]) : got === undefined); }
            else if (one.type === "assert_trap") check(throws(() => act(one.action), ["RuntimeError"]));
            else if (one.type === "assert_exhaustion") check(throws(() => act(one.action), ["RangeError"]));
            else if (one.type === "assert_uninstantiable") check(throws(() => load(one.filename), ["RuntimeError"]));
            else if (one.type === "assert_unlinkable") check(throws(() => load(one.filename), ["LinkError", "TypeError"]));
            else if (one.type === "assert_invalid" || (one.type === "assert_malformed" && one.module_type === "binary")) check(throws(() => new WebAssembly.Module(readFile(folder + one.filename)), ["CompileError"]));
        } catch (problem) { check(false); wrong[wrong.length - 1] += ": " + problem.message; }
    }
    all += count; right += good;
}
for (const one of wrong) console.log(one);
console.log(right + " of " + all + " right");
