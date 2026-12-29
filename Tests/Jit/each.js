// Every instruction the JIT has a way of its own for, with values of every kind: what comes out has to be the same
// with and without it. Each function is new, so that it learns from the start, and is called with what it knows and
// then with what it does not expect.
const values = [0, 1, -1, 2, 3, 7, 31, 32, 33, -7, 4095, 4096, 46341, 65536, 2147483647, -2147483648, 2147483646, -0, 0.5, -2.5, 1e10, 4294967295, 4294967296.5, NaN, Infinity, -Infinity, 1e300,
    "5", "", "ab", null, undefined, true, false, 3n, { valueOf() { return 4; } }, { toString() { return "q"; } }, Symbol.iterator];
function say(value, depth = 0) {
    if (typeof value === "bigint") return value + "n";
    if (Object.is(value, -0)) return "-0";
    if (typeof value === "string") return JSON.stringify(value);
    if (typeof value === "function") return "function";
    if (typeof value === "object" && value) {
        if (depth > 2) return "...";
        if (value.length > 1000) return "length " + value.length;
        if (Array.isArray(value) || ArrayBuffer.isView(value)) return "[" + Array.from(value, one => say(one, depth + 1)) + "]";
        return "{" + Object.keys(value).map(key => key + ":" + say(value[key], depth + 1)) + "}";
    }
    return String(value);
}
let line = "", lineCount = 0;
function note(value) { line += say(value) + " "; }
function done(name) {
    let sum = 7;
    for (let index = 0; index < line.length; index++) sum = (sum * 31 + line.charCodeAt(index)) % 1000000007;
    console.log(name, sum, line.length < 400 ? line : line.length);
    line = "";
}
// `known` are arguments it can learn from.
function attempt(parameters, body, known, ...others) {
    const work = new Function(...parameters, body);
    for (const list of [...known, ...known, ...others, ...others, known[0]]) {
        try { note(work(...list)); } catch (error) { note(error && error.name ? error.name + ":" + error.message : error); }
    }
}
const loop = body => "let r = 0; for (let i = 0; i < 4; i++) { " + body + " } return r;";
const whole = [[6, 3], [9, 2]], fraction = [[1.5, 2.5], [2.25, 4]];

for (const operator of ["+", "-", "*", "/", "%", "&", "|", "^", "<<", ">>", ">>>", "<", "<=", ">", ">=", "==", "!=", "===", "!=="]) for (const left of values) {
    for (const right of values) for (const known of [whole, fraction]) attempt(["a", "b"], loop(`r = a ${operator} b;`), known, [left, right]);
    for (const known of [whole, fraction]) {
        attempt(["a", "b"], loop(`if (a ${operator} b) r = r + 1; else r = r + 3; if (!(b ${operator} a)) r = r + 7;`), known, [left, 2], [3, left], [left, left]);
        attempt(["a", "b"], loop(`r = [a ${operator} 3, 3 ${operator} a, a ${operator} 0, a ${operator} -2, a ${operator} 5000, a ${operator} 0.5];`), known, [left, 0]);
        if (!/[<>=]=|^[<>]$/.test(operator)) attempt(["a", "b"], loop(`let t = a; t ${operator}= b; r = t;`), known, [left, 2], [3, left]);
    }
    done(operator + " " + say(left));
}
for (const value of values) {
    for (const known of [[[5], [8]], [[1.5], [2.25]]]) for (const body of ["r = -a;", "r = +a;", "r = ~a;", "r = !a;", "let t = a; r = t++; r = [r, t];", "let t = a; r = t--; r = [r, t];", "let t = a; r = ++t;", "let t = a; r = --t;",
        "let t = a; t++; t++; t--; r = t;", "let t = a; t--; r = t;", "let t = a; t += i; r = t;", "r = a ? 1 : 2;", "if (a) r = 1;", "if (!a) r = 1;", "r = a && 5;", "r = a || 5;", "r = a ?? 5;", "r = typeof a;", "r = a === undefined;", "r = a === null;", "r = a == null;",
        "r = [i, a, a]; a = i; r.push(a);", "a++; r = a;", "a = a; r = a; a = r;", "let t = [a]; t[0]++; r = t;", "let t = { x: a }; t.x++; t.x += 2; r = t;", "let t = { x: a }; r = t.x--; r = [r, t.x];", "r = [a, r = a, a];"])
        attempt(["a"], loop(body), known, [value]);
    done("one " + say(value));
}

// Elements: arrays, typed arrays, and what only looks like them; at places in, at the edges of and outside.
const kinds = [Int8Array, Uint8Array, Uint8ClampedArray, Int16Array, Uint16Array, Int32Array, Uint32Array, Float32Array, Float64Array];
if (typeof Float16Array === "function") kinds.push(Float16Array);
const makers = [() => [1, 2.5, "x", { y: 1 }, 5], () => [1, , 3], () => ({ 0: 4, 1: "o" }), () => "word", () => new Proxy([1, 2], {}), () => Object.freeze([1, 2]), () => (function () { return arguments; })(1, 2), () => new BigInt64Array(3),
    ...kinds.map(Kind => () => Kind.from([1, 200, -3.7, 70000, 0.5]))];
const places = [0, 1, 4, 5, 6, -1, 1.0, 1.5, -0, "1", "length", NaN, undefined, 4294967295, 2147483647];
for (let index = 0; index < makers.length; index++) {
    const make = makers[index];
    for (const place of places) {
        attempt(["a", "p"], loop("r = a[p];"), [[make(), 0], [make(), 1]], [make(), place], [[7, 8], place]);
        attempt(["a", "p"], loop("r = a[p]; r = [r, a[p + 1], a[i]];"), [[make(), 0]], [make(), place], [[7, 8], 0.5]);
        for (const value of [3, -200, 1.75, 1e20, NaN, "9", null, { z: 1 }, 5n]) attempt(["a", "p", "v"], loop("a[p] = v; r = [a[p], a.length];"), [[make(), 0, 1], [make(), 1, 1]], [make(), place, value], [[7, 8], place, value]);
        attempt(["a", "p"], loop("a[p]++; a[p] += 2; r = a;"), [[make(), 0]], [make(), place]);
    }
    attempt(["a"], loop("r = a.length; r = [r, a.length];"), [[make()]], [[1]], ["abc"], [{ length: "l" }], [null], [5]);
    done("elements " + index);
}
{   // Buffers that shrink, go, or may not be written to.
    const attemptOn = (buffer, change, name) => {
        const array = new Int32Array(buffer), read = new Function("a", loop("r = [r, a[0], a[3]];")), write = new Function("a", loop("a[0] = i; a[3] = i + 0.5; r = a.length;"));
        for (let turn = 0; turn < 4; turn++) { if (turn === 2) change(buffer); try { note(read(array)); note(write(array)); note(read(array)); } catch (error) { note(error.message); } }
        done(name);
    };
    attemptOn(new ArrayBuffer(16, { maxByteLength: 32 }), buffer => buffer.resize(8), "a smaller buffer");
    attemptOn(new ArrayBuffer(16), buffer => { if (buffer.transfer) buffer.transfer(); }, "a buffer that is gone");
    if (ArrayBuffer.prototype.transferToImmutable) attemptOn(new ArrayBuffer(16).transferToImmutable(), () => 0, "a buffer that stays as it is");
}

// Properties: where they were, elsewhere, deleted, read-only, with functions behind them, inherited, exotic.
class Base { get g() { return this.x + 1; } set g(value) { this.x = value; } m(v) { return [this.x, v]; } }
class Derived extends Base { constructor() { super(); this.a = 1; this.x = 2; } }
const objects = [() => ({ x: 1 }), () => ({ a: 1, x: 2 }), () => ({ b: 0, a: 1, x: "s" }), () => new Derived, () => Object.freeze({ x: 3 }), () => ({ get x() { return 4; } }), () => ({ get x() { return 4; }, set x(v) { this.y = v; } }), () => Object.create({ x: 5 }),
    () => { const o = { x: 1, y: 2, z: 3 }; delete o.x; return o; }, () => { const o = {}; for (let i = 0; i < 40; i++) o["p" + i] = i; o.x = 6; return o; }, () => [1, 2], () => "text", () => 5, () => null, () => undefined, () => new Proxy({ x: 7 }, {}), () => Object.defineProperty({}, "x", { value: 8, configurable: true }), () => globalThis, () => function x() {}];
for (let index = 0; index < objects.length; index++) {
    const make = objects[index];
    for (const known of [() => ({ x: 1 }), () => ({ a: 1, x: 2 })]) for (const body of ["r = o.x;", "r = [o.x, o.y, o.x];", "o.x = i; r = o.x;", "o.x = { i }; r = o.x;", "o.x = r = o.x; ", "o.x++; r = o.x;", "r = o.g; o.g = 3; r = [r, o.g];", "r = o.m ? o.m(i) : 0;", "o.n = i; r = o.n; delete o.n;", "const q = o.x; o.x = 0; r = q;"]) {
        attempt(["o"], loop(body), [[known()], [known()]], [make()]);
        attempt(["o"], "'use strict';" + loop(body), [[known()]], [make()]);
    }
    try { delete globalThis.x; } catch (error) {}
    done("properties " + index);
}

// Variables of functions around, before they have a value, and changed by others.
const pieces = {
    closures: "let a = 1, b = 'b', c = 2.5, d = { d: 1 }, e = 5; const f = () => { a++; b = b + 1; c = c * 2; d = [d]; e = a; return a + e; }; for (let i = 0; i < 6; i++) { f(); r = [a, b, c, e, r && 1]; a = a + 1; } return r;",
    inner: "let a = 1, b = 'b', c = 2.5, d = 4, e = 6; const f = n => { let s = 0; for (let i = 0; i < n; i++) { s = s + a + c + d + e; a = i; d = s; e = c; r = (b = 'q' + i); c = (d = 3.5); } return [s, a, b, c, d, e, r]; }; return f(9);",
    early: "const f = n => { let s = 0; for (let i = 0; i < n; i++) s += late; return s; }; const g = n => { for (let i = 0; i < n; i++) late = i; return 1; }; try { r = f(5); } catch (e) { r = e.message; } try { g(5); } catch (e) { r += e.message; } let late = 2; return [r, f(9), g(9), f(9), late];",
    earlyHere: "for (let i = 0; i < 9; i++) { try { if (i > 5) r = [r, late]; r = late2; let late2 = i; } catch (e) { r = e.message; } } let late = 1; return r;",
    switches: "for (let i = 0; i < 20; i++) switch (i % 5) { case 0: r += 1; case 1: r += 10; break; case 2: continue; case 3: r = r * 2; break; default: r -= 1; } return r;",
    tries: "for (let i = 0; i < 20; i++) { try { if (i % 3 === 0) throw i; r += 1; try { if (i % 4 === 0) throw 'x'; } finally { r += 100; } } catch (e) { r += typeof e === 'number' ? e : 1000; } finally { r++; if (i === 17) return r; } } return r;",
    iterators: "for (const [k, { v = 3, ...rest } = {}] of [[1, { v: 2, w: 1 }], [2], ['a', { z: 1 }]]) { r = [r, k, v, rest]; } for (const k in { p: 1, q: 2 }) r = [k, r]; const [x, , y = 4, ...z] = [1, 2, , 5, 6]; return [r, x, y, z];",
    generators: "function* g(n) { let t = 0; for (let i = 0; i < n; i++) { const got = yield t; t += i; if (got) t += got; } return t; } const it = g(9); for (let i = 0; i < 12; i++) r = [i, it.next(i % 3)]; return [r, ...g(6)];",
    calls: "const f = (a, b, c) => { for (let i = 0; i < 3; i++) a = [a, b, c, i].length; return [a, b, c]; }; const h = n => n < 2 ? n : h(n - 1) + h(n - 2); const m = { x: 5, m(n) { return n ? this.m(n - 1) : this.x; } }; for (let i = 0; i < 6; i++) r = [f(1), f(1, 2, 3, 4), h(9), m.m(6), Math.sqrt(i), Math.floor(i + 0.5), Math.max(i, 2), f.call(null, i), f.apply(null, [i, i])]; return r;",
    argumentsOf: "function f(a, b) { let s = 0; for (let i = 0; i < arguments.length; i++) { s += arguments[i]; a = i; } return [s, arguments[0], a]; } for (let i = 0; i < 6; i++) r = [f(1, 2, 3), f(5)]; return r;",
    deep: "const f = n => n === 0 ? 0 : 1 + f(n - 1); try { r = f(1e7); } catch (e) { r = e.name; } return [r, f(50)];",
    failing: "const f = (n, o) => { let s = 0; for (let i = 0; i < 9; i++) { s += i; if (i === n) o.x.y; } return s; }; for (let n = 0; n < 12; n++) try { r = [r, f(n, {})]; } catch (e) { r = [r, e.message]; } return r;",
    text: "let s = ''; for (let i = 0; i < 50; i++) { s += i; s = s + 'x'; if (s > 'z') r++; if (s === 'q') r--; r += s.length; } return [s, r];",
    big: "let b = 1n; for (let i = 0; i < 70; i++) { b = b * 3n + BigInt(i); r = b > 5n; b ^= 1n; } return [b, r, -b, b >> 3n];",
    classes: "class P { #h = 1; static s = 2; constructor(x) { this.x = x; } get h() { return this.#h; } up() { this.#h += this.x; return this; } } class Q extends P { up() { super.up(); return this; } } for (let i = 0; i < 9; i++) r = [new Q(i).up().up().h, new P(i).x, Q.s, #a(i)]; return r;".replace(", #a(i)", ""),
    stack: "const o = { a: 1, b: [1, 2, 3], c: { d: 4 } }; let k = 0; for (let i = 0; i < 9; i++) { r = o.a = o.b[i % 3] = k = i; r = [r, o.b[k % 3]++, o.c.d--, o.c.d **= 1, (k, i), o?.c?.d, o.q ??= i, o.b[1] ||= 5, [k, r] = [r, k]]; if (r.length > 9) r = 1; r = [String(r).length, k && 1]; k = i; } return [r, o];",
    globals: "for (let i = 0; i < 9; i++) { shared = i; r += shared; shared++; r = r + (typeof nothing === 'undefined' ? 1 : 0); } return [r, shared];",
};
for (const name in pieces) { attempt([], "let r = 0; " + pieces[name], [[], []], [], []); attempt([], "'use strict'; var shared; let r = 0; " + pieces[name], [[], []], []); done(name); }
// Variables and arguments by their number, which have instructions of their own: the first four, up to 255, and beyond.
const steps = v => `r = [${v}, i]; ${v} = i; r = ${v} = i + 0.5; ${v}++; ${v}--; ++${v}; r = [r, ${v}--, ${v}]; ${v} += i; ${v} += 0.5; r = [r, ${v}]; ${v} = 7; for (let j = 0; j < 3; j++) { ${v}++; ${v} += j; } for (let j = 0; j < 3; j++) ${v}--; r = [r, ${v}]; if (i === 3) ${v} = 's'; ${v} += 1; r = [r, ${v}]; if (i === 4) ${v} = 2147483647; ${v}++; r = [r, ${v}]; ${v} = i;`;
const names = (letter, count) => Array.from({ length: count }, (_, index) => letter + index);
for (const kind of ["var", "let"]) for (const number of [0, 1, 2, 3, 4, 5, 200, 299]) {
    const declared = `${kind} ${names("v", number < 200 ? 7 : 300).map((name, index) => name + " = " + index)}; `;
    attempt([], `var r = 0; ${declared} for (var i = 0; i < 6; i++) { ${steps("v" + number)} } return r;`, [[], []], []);
    attempt([], `${declared} var r = 0; for (var i = 0; i < 6; i++) { ${steps("v" + number)} } return r;`, [[], []], []);
    if (number < 6) {
        const parameters = names("v", 7);
        attempt(parameters, `var r = 0; for (var i = 0; i < 6; i++) { ${steps("v" + number)} } return r;`, [[1, 2, 3, 4, 5, 6, 7]], [1.5, 2.5, 3.5, 4.5, 5.5, 6.5, 7.5], ["a", "b", "c", "d", "e", "f"], []);
        // The same from a function inside; which it names first has the first number there.
        const order = [...names("v", 7).filter((_, index) => index !== number).slice(0, number), "v" + number];
        attempt([], `${declared} const f = () => { var r = [${order}]; for (var i = 0; i < 6; i++) { ${steps("v" + number)} } return r; }; return [f(), f(), v${number}];`, [[], []], []);
    }
    done(kind + " " + number);
}
// Every value through every way there is to put it somewhere and get it back.
for (const value of [...values, 4, 5, 6, 8, 127, 128, 255, 256, 32767, 32768, 1.5, [1], () => 1]) {
    for (const number of [0, 1, 2, 3, 4, 299]) {
        const all = names("v", number < 200 ? 7 : 300), v = "v" + number, use = `${v} = a; r = [${v}, r = ${v} = a, ${v}]; ${v} = i; r = [r, ${v}]; ${v} = a;`;
        attempt(["a"], `var r = 0, ${all}; for (var i = 0; i < 4; i++) { ${use} } return r;`, [[1], ["s"]], [value]);
        if (number > 200) continue;
        attempt([...all, "a"], `var r = 0; for (var i = 0; i < 4; i++) { ${use} } return r;`, [[0, 0, 0, 0, 0, 0, 0, 1]], [0, 0, 0, 0, 0, 0, 0, value], [value, value, value, value, value, value, value, value]);
        const order = [...names("v", 7).filter((_, index) => index !== number).slice(0, number), v];
        for (const kind of ["var", "let"]) attempt(["a"], `${kind} ${all}; const f = a => { var r = [${order}]; for (var i = 0; i < 4; i++) { ${use} } return r; }; return [f(a), f(a), ${v}];`, [[1], ["s"]], [value]);
    }
    attempt(["a"], loop("const o = { x: a, l: [a, a] }; r = [o.x, o.l[i & 1]]; o.x = i; o.l[0] = a; o.x = a; r = [r, o.x, o.l]; let q = (r, a), s = [q, a, q]; [q, r] = [r, q]; r = [q, r, s, (o.l[i] = a), (o.x = a)];"), [[1], ["s"]], [value]);
    done("moved " + say(value));
}
// Calls: what the function that is called finds, and what the one that calls gets back.
for (const strict of ["", "'use strict';"]) for (const [head, call] of [["function f(a, b, c)", "f"], ["const f = (a, b, c) =>", "f"], ["const o = { x: 1, f(a, b, c)", "o.f"], ["class C { static f(a, b, c)", "C.f"]]) for (const body of [
    "var u, w; let z; var r = [a, b, c, u, w, z, typeof u, u === undefined, w == null, z === null]; u = a; w = b; z = c; return [r, u, w, z];", "return;", "", "return a;", "if (a) return b;", "return [typeof this, this === undefined, this && this.x];",
    "a = b; b = 5; c = [a, b]; return [a, b, c];", "for (var i = 0, s = 0; i < 5; i++) s += i; return [s, i];", "for (var i = 0; i < 5; i++) if (i === a) return i; return u; var u;", "const g = () => [a, u, a = b]; var u = c; return [g(), a, g()];",
    "var u = a; const g = () => u; return g();", "let u = b; { let u = a; var g = () => u; } u = a; return u;", "throw a;", "try { throw a; } catch (e) { return [e, u]; } finally { var u = b; }", "var u; for (let i = 0; i < 3; i++) { let n; if (i === 1) n = i; u = [u, n]; } return u;", "return new.target;", "var e = new Error('x'); return e.stack.split('\\n').length;"]) {
    if (body.includes("new.target") && head.includes("=>")) continue;
    const text = `${strict} ${head} { ${body} } ${head.includes("{") ? "};" : ";"} const list = [];
        for (let i = 0; i < 5; i++) { for (const work of [() => ${call}(), () => ${call}(p), () => ${call}(p, q), () => ${call}(p, q, i), () => ${call}(p, q, i, 9)]) try { list.push(work()); } catch (e) { list.push(e, 1); }
            let a = 0; try { a = ${call}(p, i); a = [a, ${call}(i), ${call}(i, i, i, i)]; } catch (e) { a = [a, e]; } list.push(a); } return list;`;
    for (const known of [[[1, 2]], [["s", {}]]]) attempt(["p", "q"], text, known, [0, null], [undefined, 1.5]);
    done("calls " + call + (strict && " strict") + " " + body.slice(0, 30));
}
attempt(["a"], "let r = 0; for (let i = 0; i < 5; i++) { r = [" + Array.from({ length: 300 }, (_, index) => index + 0.25) + "][i + 290] + 1000.125; r = [r, 7777.5, 8888.5 + i]; } return r;", [[1], [2]], [3]);
attempt(["o", "k"], loop("r = o[k](i); r = [r, o[k](r)]; o[k](0);"), [[{ m(v) { return [v, this.x]; }, x: 1 }, "m"]], [[v => v, v => [v]], 1], [[v => v], 0.5], [{ 0: v => 5 }, 0]);
attempt(["f"], loop("r = f[1](i); r = [r, f[0](r)]; f[i & 1](0);"), [[[v => v, v => [v]]]], [[1, 2]], ["ab"], [new Uint8Array(2)]);
attempt(["a"], loop("r = +(a * 2); r = [r, +(i - 1), +(a / 3)]; let t = false; r.push(t, false); if (a > 2) t = true; r.push(t);"), [[1], [5]], [2.5], ["3"]);
attempt(["o"], loop("r = o.x ??= 5; r = [r, o.y ||= i, o.z &&= 2, o.l[0] ??= 3, o.l[1] ||= 4, o.l[0] &&= 6]; o.x = null; o.l[0] = undefined;"), [[{ l: [1, 2] }], [{ x: 2, z: 3, l: [0, 0] }]], [{ y: 1, l: [] }]);
attempt(["l", "s"], loop("({ a: l[i], b: l[i + 1] } = s); [l[0], l[2]] = [l[2], i]; r = [r, l[i], l[0]]; r = [String(r).length, l.length];"), [[[1, 2, 3], { a: 5, b: "x" }]], [[1.5], { a: {} }], [{}, 5], ["ab", { a: 1 }]);
attempt([], "class P { #v = 1; get #p() { return this.#v; } set #p(v) { this.#v = v; } go(n) { let r = 0; for (let i = 0; i < n; i++) { this.#p = i; r += this.#p; } return r; } } const p = new P; return [p.go(5), p.go(9)];", [[], []], []);
done("the rest");

// What machine code remembers of an object's class, and of the functions it calls, must be forgotten when it is no longer so.
// Each work is learned first (many times), then something changes, then it is done again.
{
    const make = () => {
        class Base { constructor(v) { this.v = v; } one() { return this.v; } two() { return "two"; } get got() { return this.v + 1; } add(x) { this.v = x; return this; } }
        class More extends Base { constructor(v) { super(v); this.w = 1; } three(x, y) { return [this.one(), x, y]; } }
        return { Base, More, o: new More(5), p: new More(6), q: new Base(7) };
    };
    const works = {
        "one": s => s.o.one(), "two of three": s => [s.o.two(), s.p.two(), s.q.two()], "a function on a prototype": s => s.o.one, "none": s => s.o.nothing, "three": s => s.o.three(1, 2),
        "own": s => s.o.v, "own of another": s => { s.p.v = 8; return s.p.v; }, "a getter": s => s.o.got, "add": s => s.o.add(3).v, "too few": s => s.o.three(1), "too many": s => s.o.three(1, 2, 3, 4), "of an array": s => [1, 2, 3].at(1), "of a view": s => new Uint8Array(3).fill(1).at(1),
    };
    const changes = {
        "nothing": s => {}, "another function": s => { s.Base.prototype.one = () => "new"; }, "one closer": s => { s.More.prototype.one = () => "closer"; }, "one of its own": s => { s.o.one = () => "own"; }, "none": s => { delete s.Base.prototype.one; },
        "many more": s => { for (let i = 0; i < 40; i++) s.Base.prototype["more" + i] = i; s.Base.prototype.two = () => "2nd"; }, "others gone": s => { delete s.Base.prototype.two; s.Base.prototype.two = () => "back"; }, "another prototype": s => { Object.setPrototypeOf(s.o, { one: () => "elsewhere", two: () => 2, nothing: 1 }); },
        "another in between": s => { Object.setPrototypeOf(s.More.prototype, { one: () => "between", two: () => 22 }); }, "a getter": s => { Object.defineProperty(s.Base.prototype, "one", { get() { return () => "got" + this.v; } }); }, "a getter of its own": s => { Object.defineProperty(s.o, "v", { get: () => "mine" }); },
        "frozen": s => { Object.freeze(s.o); Object.freeze(s.p); }, "something at the root": s => { Object.prototype.nothing = 9; }, "nothing left": s => { delete s.o.v; delete s.o.w; }, "in another order": s => { delete s.o.v; s.o.v = 11; }, "an array's": s => { const own = Array.prototype.at; Array.prototype.at = () => "at"; s.end = () => { Array.prototype.at = own; }; },
        "one that needs more": s => { s.More.prototype.three = function (x, y, z) { return [z, y, x]; }; }, "one that changes what it gets": s => { s.More.prototype.three = function (x, y) { x = [y]; y = this; const f = () => x; return f(); }; }, "one that throws": s => { s.More.prototype.three = function () { throw this.v; }; },
        "no function": s => { s.More.prototype.three = 5; s.Base.prototype.one = null; }, "one of QuickJS's own": s => { s.Base.prototype.one = Object.prototype.toString; s.More.prototype.three = Math.max; }, "a generator": s => { s.More.prototype.three = function* (x) { yield x; }; }, "a class": s => { s.More.prototype.three = class {}; }, "a bound one": s => { s.More.prototype.three = ((a, b) => [a, b]).bind(null, 3); },
        "one with arguments": s => { s.More.prototype.three = function () { return arguments.length + this.v; }; }, "one that goes deep": s => { let n = 0; s.More.prototype.three = function f(x, y) { return ++n % 50 ? this.three(y, x) : n; }; },
    };
    for (const work in works) for (const change in changes) {
        // Twice: a new function for each, and one that has seen it all.
        const s = make(), again = new Function("s", "work", "const list = []; for (let i = 0; i < 60; i++) list[i & 3] = work(s, i); return list;"), say = () => { try { note(again(s, works[work])); } catch (e) { note(String(e)); } };
        say(); changes[change](s); say(); say(); s.end?.(); delete Object.prototype.nothing;
    }
    done("what changes");
    // Shapes that go, and whose place is taken by others.
    for (let round = 0; round < 60; round++) { const o = {}; for (let i = 0; i <= round % 7; i++) o["k" + (round * 3 + i) % 11] = i; class A { m() { return this.k3 ?? round; } } Object.setPrototypeOf(o, A.prototype); let sum = 0; for (let i = 0; i < 40; i++) sum += o.m(); note(sum); }
    done("shapes that go");
    // Globals; the ends of functions in the middle of something; truth as a number.
    globalThis.shared = 1; const read = new Function("n", "let r = 0; for (let i = 0; i < n; i++) r += (typeof shared).length + shared + Math.abs(-1) + (typeof neverThere).length; return r;"), again = () => { try { note(read(50)); note(read(3)); } catch (e) { note(String(e)); } };
    again(); globalThis.shared = 2; again(); delete globalThis.shared; again(); globalThis.shared = 4; for (let i = 0; i < 50; i++) globalThis["another" + i] = i; again(); Object.defineProperty(globalThis, "shared", { get: () => 7, configurable: true }); again(); delete globalThis.shared; Object.prototype.shared = 5; again(); delete Object.prototype.shared; again();
    const abs = Math.abs; Math.abs = () => 100; globalThis.shared = "x"; again(); Math.abs = abs;
    const ends = new Function("a", "o", "switch (a) { case 1: return o; case 2: switch (o) { case o: { const s = [a]; return s; } } case 'x': return; case o: return +(a === o); default: for (const x of [o, 2]) { try { return x; } finally { if (a === 9) return +(a < o); } } }");
    const callEnds = new Function("f", "list", "const r = []; for (let i = 0; i < 40; i++) for (const a of list) r[i % 30] = f(a, list[i % list.length]); return r;"), object = { x: 1 };
    for (let round = 0; round < 3; round++) note(callEnds(ends, [1, 2, "x", object, 5, 9, 1.5, null, "yz"]));
    done("globals and ends");
}
{
    const kinds = ["Int8", "Uint8", "Int16", "Uint16", "Int32", "Uint32", "Float32", "Float64"], places = [0, 1, 7, 8, 9, 14, 15, 16, 17, -1, 4294967295, 0.5, "2", undefined, 1e20], values = [0, 1, -1, 127, 128, 255, 65535, 2147483647, 2147483648, 4294967295, -2147483648, 1.5, -0, NaN, Infinity, 1e300, "3", null, {}, 5n];
    for (const kind of kinds) for (const order of [", true", ", false", ""]) {
        const get = new Function("d", "at", `for (let i = 0; i < 40; i++) d.get${kind}(i & 7${order}); return d.get${kind}(at${order});`), set = new Function("d", "at", "v", `for (let i = 0; i < 40; i++) d.set${kind}(i & 7, i${order}); d.set${kind}(at, v${order}); return new Uint8Array(d.buffer);`);
        const getAll = new Function("d", "list", `const got = []; for (const at of list) try { got.push(d.get${kind}(at${order})); } catch (e) { got.push(String(e)); } return got;`), setAll = new Function("d", "list", "values", `const got = []; for (const at of list) for (const v of values) try { got.push(d.set${kind}(at, v${order}), new Uint8Array(d.buffer).join()); } catch (e) { got.push(String(e)); } return got;`);
        const full = () => { const d = new DataView(new ArrayBuffer(20), 2, 16); for (let i = 0; i < 16; i++) d.setUint8(i, i * 37 + 129); return d; };
        for (const at of places) { try { note(get(full(), at)); } catch (e) { note(String(e)); } for (const v of [1, 2147483648, "x"]) try { note(set(full(), at, v)); } catch (e) { note(String(e)); } }
        for (let round = 0; round < 4; round++) { note(getAll(full(), places)); note(setAll(full(), places, values)); }
        // Its memory goes, or becomes shorter; and others are asked the same.
        const work = new Function("d", `for (let i = 0; i < 60; i++) d.get${kind}(0${order}); return d.get${kind}(8${order});`), gone = full(), short = new DataView(new ArrayBuffer(32, { maxByteLength: 64 }), 0, 24);
        note(work(gone)); gone.buffer.transfer(); try { note(work(gone)); } catch (e) { note(String(e)); }
        note(work(short)); short.buffer.resize(10); try { note(work(short)); } catch (e) { note(String(e)); } short.buffer.resize(40); note(work(short));
        for (const other of [{ ["get" + kind]: () => "other" }, new Uint8Array(20), null, Object.create(full())]) try { note(work(other)); } catch (e) { note(String(e)); }
    }
    const times = new Function("a", "b", "let r = []; for (let i = 0; i < 40; i++) r[i & 3] = Math.imul(a + i, b); return r;");
    for (const a of values) for (const b of values) try { note(times(a, b)); } catch (e) { note(String(e)); }
    done("views and imul");
}
// Something that runs for long: a small processor, as emulators in games are, of short methods that call each other. In the
// middle its class changes, its memory is another, or an address is far away.
{
    class Machine {
        constructor() { this.bytes = new Uint8Array(4096); this.view = new DataView(this.bytes.buffer); this.r = new Int32Array(8); this.f = new Float32Array(8); this.pc = 0; this.t = 0; this.steps = 0; this.log = []; }
        isMemory(a) { return (a & 0xF0000000) === 0x10000000; }
        r8(a) { return this.isMemory(a) ? this.bytes[a & 4095] : 0; } r16(a) { return this.isMemory(a) ? this.view.getUint16(a & 4094, true) : 0; } r32(a) { return this.isMemory(a) ? this.view.getUint32(a & 4092, true) : 0; }
        w8(a, v) { this.isMemory(a) && (this.bytes[a & 4095] = v); } w16(a, v) { this.isMemory(a) && this.view.setUint16(a & 4094, v, true); } w32(a, v) { this.isMemory(a) && this.view.setUint32(a & 4092, v >>> 0, true); }
        get(i) { return this.f[i & 7]; } set(i, v) { this.f[i & 7] = v; } signed(a) { return this.r16(a) << 16 >> 16; } add(a, b) { const c = a + b; this.t = +(c > 2147483647 || c < -2147483648); return c | 0; }
        step() {
            const code = this.r16(this.pc), n = code >> 8 & 7, m = code >> 4 & 7, k = code & 15, r = this.r; this.steps++; this.pc = this.pc + 2 >>> 0;
            switch (code >> 12) {
                case 0: r[n] = r[m]; return; case 1: r[n] = this.add(r[n], r[m]); return; case 2: r[n] = this.r32(r[m] + k * 4); return; case 3: this.w32(r[n] + k * 4, r[m]); return; case 4: this.t = +(r[n] >= r[m]); return;
                case 5: if (this.t) this.pc = this.pc + (code << 24 >> 24) * 2 >>> 0; return; case 6: r[n] = this.r8(r[m] + k); this.w8(r[m] + k, r[n] + 1); return; case 7: { const v = Math.imul(r[n], r[m]); r[n] = v; this.t = v & 1; return; }
                case 8: this.set(n, this.get(n) + this.get(m) * 0.5); return; case 9: this.set(n, r[m]); r[n] = this.get(k); return; case 10: r[n] = this.signed(r[m] + k); return; case 11: this.w16(r[n] + k, r[m]); return;
                case 12: r[n] = r[n] + (code << 24 >> 24); return; case 13: this.log.length < 50 && this.log.push(this.steps + ":" + r[n]); return; case 14: r[n] = r[m] >>> k ^ r[n]; return; default: this.pc = 0x10000000 + (code & 0xFFE); return;
            }
        }
        run(count) { const last = this.steps + count; while (this.steps < last) this.step(); return [this.pc, this.t, [...this.r], [...this.f], this.bytes.reduce((sum, one) => (sum * 31 + one) | 0, 0)]; }
    }
    const build = seed => { const m = new Machine; let x = seed; for (let i = 0; i < 2048; i++) { x = Math.imul(x, 1103515245) + 12345 | 0; m.view.setUint16(i * 2, x >>> 12, true); } for (let i = 0; i < 8; i++) { m.r[i] = 0x10000000 + i * 300; m.f[i] = i / 3; } m.pc = 0x10000000; return m; };
    for (let seed = 1; seed < 7; seed++) { const m = build(seed); for (let round = 0; round < 4; round++) note(m.run(9000)); note(m.log); }
    const changed = build(9), usual = Machine.prototype.r32, isMemory = Machine.prototype.isMemory;
    note(changed.run(9000)); Machine.prototype.r32 = function (a) { return usual.call(this, a) ^ 1; }; note(changed.run(9000)); Machine.prototype.unusual = 1; note(changed.run(9000)); delete Machine.prototype.unusual; Machine.prototype.r32 = usual; note(changed.run(9000));
    changed.isMemory = a => a > 0; note(changed.run(9000)); delete changed.isMemory; note(changed.run(9000)); Machine.prototype.isMemory = function (a) { return this.nothing ?? isMemory.call(this, a); }; note(changed.run(9000)); changed.nothing = false; note(changed.run(3000)); changed.nothing = undefined;
    changed.pc = 0x90000000; note(changed.run(3000)); changed.pc = 0x10000000; changed.view = new DataView(new ArrayBuffer(64)); try { note(changed.run(9000)); } catch (e) { note(String(e)); } changed.view = { getUint16: () => 0x1123, getUint32: () => 1.5, setUint32() {}, setUint16() {} }; note(changed.run(3000)); changed.r = [1, 2, 3, 4, 5, 6, 7, 8]; try { note(changed.run(3000)); } catch (e) { note(String(e)); }
    done("a small processor");
}
// The same functions work for one object for long, and then for another of the same class with other properties; or they take turns.
{
    class Kind { constructor(more) { if (more) this.first = 7; this.v = 1; this.n = 0; if (more > 1) this.last = 1; } get1(a) { return this.v + a; } add(a) { this.n = this.n + this.get1(a) | 0; return this.n; } }
    const work = new Function("o", "n", "let s = 0; for (let i = 0; i < n; i++) { s = (s + o.add(i) + o.get1(1) + o.v) | 0; if (o.nothing) s++; } return s;"), turns = new Function("a", "b", "c", "n", "let s = 0; for (let i = 0; i < n; i++) { const o = i % 3 ? i % 2 ? a : b : c; s = (s + o.add(i) + o.get1(1) + o.v) | 0; } return s;");
    const made = [0, 1, 2].map(more => new Kind(more));
    for (let round = 0; round < 4; round++) for (const o of made) note(work(o, 3000));
    note(turns(...made, 9000)); made[1].extra = 5; note(turns(...made, 9000)); for (const o of made) { note(work(o, 3000)); o.nothing = 1; note(work(o, 3000)); note([o.n, o.v]); }
    done("one kind after the other");
}
// Functions that are made again and again, with names, properties and what they share; and in a function with many constants.
{
    const few = new Function("p", "n", "const all = []; for (let i = 0; i < n; i++) { let v = i; const add = (a, b = 1) => v += a + b, get = () => v + p, named = function () { return named.name; }, own = { m() { return v; }, get g() { return p; }, f: x => x, [\"c\" + i % 3]: () => i }; add(i); all[i % 9] = [add, get, named, own.m, own.f, x => [x, v], class { s() { return v; } }]; } return all;");
    const many = new Function("n", "let v = 5; const list = []; for (let i = 0; i < n; i++) { " + Array.from({ length: 270 }, (_, index) => `const f${index} = a => a + v + ${index}.5; if (i % 90 === ${index % 90}) list.push(f${index});`).join(" ") + " v++; } return list;");
    const about = f => [f.name, f.length, Object.getOwnPropertyNames(f).join(), typeof f.prototype, Object.getPrototypeOf(f) === Function.prototype, ...["name", "length"].map(name => { const d = Object.getOwnPropertyDescriptor(f, name); return d ? [d.value, d.writable, d.enumerable, d.configurable] : 0; })];
    for (let round = 0; round < 4; round++) { for (const list of few("p" + round, 300)) { note(list.map(about)); note([list[0](2), list[1](), list[2](), list[3]?.call(), list[4](3), list[5](4)]); } const list = many(100); note(list.length); note([list[3], list[200], list.at(-1)].map(f => [f(1), ...about(f)])); }
    const one = few("x", 60)[2]; one[1].extra = 1; delete one[4].name; note(few("y", 60)[1].map(about)); Object.setPrototypeOf(one[0], null); note(about(one[1])); note(few("z", 60)[1].map(about));
    done("functions made");
}
// Short methods that are in their callers, and then have to do much more than usual.
{
    class Small { constructor(v) { this.v = v; } one(a) { return this.v; } two(a, b) { return this.one(a) + b; } three(a, b, c) { return this.two(a, b) + c; } }
    const strange = { text: () => { const o = new Small(0); let n = 0; Object.defineProperty(o, "v", { get() { return ("t" + n++ % 7).repeat(3) + [n % 5, { toString: () => "o" }].join("-"); } }); return o; }, throws: () => { const o = new Small(0); let n = 0; Object.defineProperty(o, "v", { get() { if (++n % 9 === 0) throw new Error("no " + n); return n; } }); return o; },
        other: () => ({ one: a => a, two: (a, b) => [a, b], three: (...all) => all.length }), closer: () => { const o = new Small(3); o.one = function (a) { return String(this.v + a).padStart(5, "x"); }; return o; }, big: () => new Small(12345678901234567890n), none: () => null };
    for (const kind in strange) {
        const work = new Function("o", "n", "const r = []; for (let i = 0; i < n; i++) { try { r[i % 20] = o.three(i, 2, 3); r[20 + i % 7] = [o.two(i, 1), o.one(i)]; } catch (e) { r[27] = String(e); } } return r;"), usual = new Small(5), other = strange[kind]();
        for (let round = 0; round < 6; round++) { note(work(usual, 2000)); note(work(other, 50)); note(work(other, 700)); }
    }
    done("more than usual");
}
Promise.resolve(0).then(async () => { let r = 0; for (let i = 0; i < 9; i++) { r += await i; for await (const v of [i, Promise.resolve(1)]) r += v; } note(r); done("async"); });

// What objects have not, and what many kinds of them have or inherit: remembered until it is no longer so.
{
    class Root { constructor(kind) { this.kind = kind; } said() { return "root"; } }
    class Middle extends Root { }
    const kinds = [];
    for (let kind = 0; kind < 24; kind++) { const Kind = class extends (kind & 1 ? Middle : Root) { constructor() { super(kind); for (let n = 0; n <= kind % 5; n++) this["own" + kind + n] = n; } }; kinds.push(Kind); }
    const objects = kinds.map(Kind => new Kind());
    const look = o => `${o.isIt} ${o.isLate} ${o.kind} ${typeof o.said}`, one = o => o.isIt, late = o => o.isLate, call = o => o.said(), kind = o => o.kind;
    const all = what => { let text = ""; for (let turn = 0; turn < 60; turn++) { text = ""; for (const o of objects) text += [one(o), late(o), kind(o), call(o)].join() + ";"; for (let n = 0; n < 6; n++) text += one(objects[3]) + look(objects[3]); } note(text); done("not there: " + what); };
    all("absent");
    objects[3].isIt = 1; all("one has it");
    kinds[4].prototype.isIt = 2; all("a class has it");
    Middle.prototype.isIt = 3; all("what classes come from has it");
    delete objects[3].isIt; all("one has it no more");
    delete Middle.prototype.isIt; all("nor what it comes from");
    Object.prototype.isLate = 4; all("everything has it");
    delete Object.prototype.isLate; all("nothing has it");
    Object.setPrototypeOf(Middle.prototype, { said() { return "other"; }, isLate: 5 }); all("another comes before");
    Object.setPrototypeOf(objects[6], { isIt: 6, said: () => "alone" }); all("one comes from another");
    Object.defineProperty(Root.prototype, "isIt", { get() { return "got " + this.kind; }, configurable: true }); all("it is asked for");
    delete Root.prototype.isIt; all("no longer");
    Root.prototype.said = function () { return "new " + this.kind; }; all("a method is another");
    objects[2] = new Proxy(objects[2], { get: (o, name) => name === "isIt" ? "by proxy" : o[name] }); all("a proxy");
    Object.setPrototypeOf(kinds[8].prototype, new Proxy({ said: () => "behind" }, { get: (o, name) => name === "isLate" ? "late" : o[name] })); all("a proxy behind");
    Object.freeze(objects[10]); objects[12] = [1, 2, 3]; objects[13] = () => 0; objects[14] = new Float32Array(3); objects[15] = "text"; objects[16] = 5; Array.prototype.said = Function.prototype.said = Float32Array.prototype.said = String.prototype.said = Number.prototype.said = () => "built in"; all("other things");
    Array.prototype.isIt = 7; Float32Array.prototype.isIt = 8; all("those have it");
    delete Array.prototype.isIt; delete Float32Array.prototype.isIt;
    for (let turn = 0; turn < 3000; turn++) { const o = { ["n" + turn % 40]: 1 }; if (turn % 7 === 0) o.isIt = turn; if (one(o) !== (turn % 7 === 0 ? turn : undefined)) { note("a shape that came where another was " + turn); break; } }
    all("after many that came and went");
    delete Array.prototype.said; delete Function.prototype.said; delete Float32Array.prototype.said; delete String.prototype.said; delete Number.prototype.said;
}

// How long typed arrays are, which a function of what they inherit from says.
{
    const long = o => { let n = 0; for (let i = 0; i < o.length && i < 9; i++) n += o.length; return n + ":" + o.length; }, all = what => { for (let turn = 0; turn < 40; turn++) { const text = []; for (const o of arrays) { try { text.push(long(o)); } catch (problem) { text.push(problem.name); } } if (turn === 39) note(text.join()); } done("how long: " + what); };
    class Own extends Float32Array { }
    class Said extends Uint8Array { get length() { return 4; } }
    const moving = new ArrayBuffer(16, { maxByteLength: 64 }), arrays = [new Float32Array(5), new Uint8Array(3), new BigInt64Array(2), new Own(7), new Said(9), new Uint16Array(moving), new Uint16Array(moving, 4, 4), new Float64Array(0), [1, 2], "text", { length: 6 }, new DataView(moving), null, Object.create(new Int8Array(4))];
    all("as made");
    moving.resize(40); all("more memory"); moving.resize(6); all("less memory");
    Object.defineProperty(arrays[0], "length", { value: 2, configurable: true }); all("one says so itself"); delete arrays[0].length;
    Object.defineProperty(Uint8Array.prototype, "length", { get() { return 8; }, configurable: true }); all("a kind says so"); delete Uint8Array.prototype.length;
    const base = Object.getPrototypeOf(Uint8Array.prototype), usual = Object.getOwnPropertyDescriptor(base, "length");
    Object.defineProperty(base, "length", { get() { return this.byteLength + 1; }, configurable: true }); all("all of them say so");
    delete base.length; all("nobody says so"); Object.defineProperty(base, "length", usual); all("as before");
    if (arrays[1].buffer.transfer) { arrays[1].buffer.transfer(); all("its memory has gone"); }
}

// Math's, with numbers of every kind, and with others in their place.
{
    const numbers = [0, -0, 1, -1, 0.5, -0.5, 0.9999999999999999, -0.9999999999999999, 1.5, -1.5, 2147483647, -2147483648, 2147483647.5, -2147483648.5, 2147483648, -2147483649, 4294967296.25, 1e300, -1e300, 5e-324, -5e-324, NaN, Infinity, -Infinity], others = ["7.5", null, undefined, true, "x", [3.5], { valueOf() { return -2.5; } }];
    const said = n => Object.is(n, -0) ? "-0" : String(n), ones = { floor: a => Math.floor(a), ceil: a => Math.ceil(a), trunc: a => Math.trunc(a), abs: a => Math.abs(a), sqrt: a => Math.sqrt(a) }, twos = { min: (a, b) => Math.min(a, b), max: (a, b) => Math.max(a, b) };
    const list = Array.from({ length: 40 }, (_, index) => index * 3), at = x => list[Math.floor(x)], between = (x, low, high) => list[Math.max(low, Math.min(high, x))], cell = (a, b) => Math.floor(Math.max(a, b) / 64), size = (x, y) => Math.sqrt(x * x + y * y), none = () => [Math.floor(), Math.max(), Math.min(5), Math.max(1, 7, 3), Math.floor(2.5, 9)].join();
    const work = usual => { let text = ""; for (const name in ones) { for (let turn = 0; turn < 60; turn++) ones[name](usual[turn % usual.length]); for (const n of numbers) text += said(ones[name](n)) + " "; } for (const name in twos) { for (let turn = 0; turn < 60; turn++) twos[name](usual[turn % usual.length], usual[(turn + 1) % usual.length]); for (const a of numbers) for (const b of numbers) text += said(twos[name](a, b)) + " "; } return text; };
    for (const usual of [[1, 2, 3], [1.5, 2.25], [-0, 0.5], [1, 2.5], [NaN], [1e10, -1e10]]) { note(work(usual)); note(work(usual)); }
    for (let turn = 0; turn < 300; turn++) { const x = turn / 7.3; note([at(x), between(turn - 50, 0, 39), between(x, 0, 39), cell(turn * 11.5 - 900, -turn), size(turn, x), none()].join()); }
    for (const n of others) for (const name in ones) { try { note(said(ones[name](n))); note(said(twos.max(n, 1)) + said(twos.min(2, n))); } catch (problem) { note(problem.name); } }
    for (const name in ones) try { ones[name](5n); } catch (problem) { note(problem.name); }
    const floor = Math.floor, max = Math.max; Math.floor = a => "mine " + a; Math.max = Math.min; note(ones.floor(2.5) + twos.max(3, 4)); Math.floor = floor; Math.max = max; note(ones.floor(2.5) + twos.max(3, 4));
    done("math");
}

// Going through lists, and taking them apart: as usual, and where somebody has changed how, or the list, meanwhile.
{
    const sum = list => { let text = ""; for (const one of list) text += one + ","; return text; }, two = list => { const [a, b] = list; return a + "|" + b; }, rest = list => { const [a, , b = "none", ...c] = list; return [a, b, c.length, c].join(); }, first = list => { for (const one of list) return one; }, nested = list => { let n = 0; for (const [a, [b, c]] of list) for (const d of [a, b, c]) n += d; return n; };
    const grows = () => { const list = [1, 2, 3]; let text = ""; for (const one of list) { if (list.length < 9) list.push(one * 2); text += one; } return text; }, shrinks = () => { const list = [1, 2, 3, 4, 5]; let text = ""; for (const one of list) { list.pop(); text += one; } return text; }, sparse = () => { const list = [1, , 3]; list[6] = 7; return sum(list); }, becomes = () => { const list = [1, 2, 3, 4]; let text = ""; for (const one of list) { if (one === 2) Object.defineProperty(list, 2, { get: () => "got" }); text += one; } return text; };
    const throws = () => { try { for (const one of [1, 2, 3]) if (one === 2) throw new Error("at " + one); } catch (problem) { return problem.message; } }, slowly = function* (list) { for (const one of list) yield one; const [a, b] = list; yield a + b; }, both = () => { const a = [1, 2], b = [3, 4]; let text = ""; for (const x of a) for (const y of b) for (const z of a) text += x + y + z; return text; }, again = n => { const [a, b] = [n, n + 1]; return a + b + (n > 0 ? again(n - 1) : 0); }, skips = () => { let n = 0; out: for (const a of [1, 2, 3]) for (const b of [1, 2, 3]) { if (b === 2) continue out; if (a === 3) break out; n += a * b; } return n; }, swaps = () => { let a = 1, b = 2; for (let turn = 0; turn < 5; turn++) [a, b] = [b, a + b]; return a + "," + b; };
    class Own extends Array { } class Other extends Array { *[Symbol.iterator]() { yield "other"; yield this.length; } }
    const lists = () => [[1, 2, 3], [], ["a"], new Own(4, 5, 6), Other.of(7, 8), new Uint8Array([9, 8]), "text", new Set([1, 2]), new Map([[1, 2]]), Object.freeze([5, 6]), [[1, 2], [3]], [undefined, null], (function () { return arguments; })(1, 2, 3), new Proxy([1, 2], {}), { length: 2 }, null, 5], takers = [sum, two, rest, first];
    const calls = [grows, shrinks, sparse, becomes, throws, both, skips, swaps, () => nested([[1, [2, 3]], [4, [5, 6]]]), () => again(12), () => [...slowly([1, 2, 3])], () => [...[1, 2], ...[3]].length, () => Math.max(...[4, 9, 2])];
    // The loops here have no lists, as those may be gone through in another way now.
    const all = (what, change = () => 0, undo = () => 0) => {
        const text = [], given = lists(); let count = 0;
        const say = call => { try { text[count++] = String(call()); } catch (problem) { text[count++] = problem.name; } };
        change();
        for (let turn = 0; turn < 40; turn++) { count = 0; for (let index = 0; index < given.length; index++) for (let taker = 0; taker < takers.length; taker++) say(() => takers[taker](given[index])); for (let index = 0; index < calls.length; index++) say(calls[index]); }
        undo();
        note(text.join(";")); done("lists: " + what);
    };
    all("as usual");
    const kind = Object.getPrototypeOf([][Symbol.iterator]()), next = kind.next, values = Array.prototype[Symbol.iterator], kept = [];
    all("next is another", () => { kind.next = function () { const result = next.call(this); if (!result.done) result.value = "n" + result.value; return result; }; }, () => { kind.next = next; }); all("as before");
    all("told of the end", () => { kind.return = function () { kept[kept.length] = this; return {}; }; }, () => { delete kind.return; }); note(kept.length + " " + kept.slice(0, 3).map(one => [...one].length)); all("told no more");
    all("a wrong answer to the end", () => { Object.prototype.return = () => 5; }, () => { delete Object.prototype.return; });
    const usual = () => { Array.prototype[Symbol.iterator] = values; };
    all("another way", () => { Array.prototype[Symbol.iterator] = function* () { yield "p"; yield "q"; }; }, usual); all("keys", () => { Array.prototype[Symbol.iterator] = Array.prototype.keys; }, usual); all("as before again");
    all("changed in the middle", () => { let count = 0; kind.next = function () { if (++count === 7) kind.next = next; return next.call(this); }; }, () => { kind.next = next; });
    all("next is asked for", () => { Object.defineProperty(kind, "next", { get: () => next, configurable: true }); }, () => { Object.defineProperty(kind, "next", { value: next, writable: true, configurable: true }); });
    { // One that somebody else has, too.
        const inside = list => { let text = ""; for (const one of [1, 2]) text += two(list) + one; return text; }; let text = ""; for (let turn = 0; turn < 30; turn++) { const held = [turn, 2, 3, 4, 5, 6, 7][Symbol.iterator](), list = [0]; list[Symbol.iterator] = () => held; text += inside(list) + sum([7, 8]) + held.next().value + sum(list) + sum([7, 8]); const again = held.next(); text += again.value + String(again.done) + sum(list) + [...held].length; } note(text); done("lists: one that is held");
    }
    const own = [1, 2]; own[Symbol.iterator] = () => ({ next: () => ({ done: true }) }); for (let turn = 0; turn < 20; turn++) note(sum(own) + two(own));
    const waits = [1, 2, 3].map(n => slowly([n, n + 1, n + 2])); let text = ""; for (let turn = 0; turn < 5; turn++) for (const one of waits) text += one.next().value + ","; note(text); waits[0].return(); done("lists: several at once");
}

// What the faster ways of new objects, constructors, loops, callbacks and characters expect, and what they do not.
{
    const litter = () => { let list = []; for (let i = 0; i < 3000; i++) list = i % 100 ? [list, { i }] : []; return list.length; };      // so that the garbage collection comes in between
    const run = work => { try { note(work()); } catch (error) { note(error && error.name ? error.name + ":" + error.message : error); } };
    // Constructors, and what happens to what they inherit after they have been learned.
    const changes = {
        nothing: () => {}, "a setter": P => Object.defineProperty(P.prototype, "y", { set(v) { this.seen = v; }, get() { return "got"; }, configurable: true }), "read only": P => Object.defineProperty(P.prototype, "y", { value: 5, writable: false }),
        "a setter further up": P => Object.defineProperty(Object.prototype, "y", { set(v) { this.up = v; }, configurable: true }), "another prototype": P => { P.prototype = { other: 1 }; }, "no prototype": P => { P.prototype = 5; }, "its prototype's": P => Object.setPrototypeOf(P.prototype, { set y(v) { this.z = v; } }),
        "a proxy above": P => Object.setPrototypeOf(P.prototype, new Proxy({}, { set(target, key, value, receiver) { return Reflect.defineProperty(receiver, "p" + String(key), { value, enumerable: true, configurable: true, writable: true }); } })), litter,
    };
    const bodies = ["this.x = a; this.y = b;", "'use strict'; this.x = a; this.y = b; this.z = a;", "this.y = b; this.x = a; this.y = a;", "this.x = a; Object.preventExtensions(this); this.y = b;", "'use strict'; this.x = a; Object.freeze(this); this.y = b;", "this.x = a; this.y = b; return { a };", "this.x = a; this.y = b; return 5;",
        "this.x = new.target === undefined; this.y = this instanceof Object;", "for (const name of ['x', 'y', 'k' + a % 3]) this[name] = b;", "this.x = { x: a, y: b }; this.y = [a]; this.a1 = 1; this.a2 = 2; this.a3 = 3; this.a4 = 4; this.a5 = 5;", "if (a > 60) throw new Error('at ' + a); this.x = a; this.y = b;", "if (a & 1) this.x = a; this.y = b; if (a & 2) this.x = b;", "this.y = b; delete this.y; this.y = a; this.x = b;"];
    for (const body of bodies) for (const [name, change] of Object.entries(changes)) {
        const P = new Function("a", "b", body), make = new Function("P", "n", "let last; for (let i = 0; i < n; i++) last = new P(i, 'b'); return last;"), few = new Function("P", "n", "let last; for (let i = 0; i < n; i++) last = new P(i); return last;");
        run(() => make(P, 40)); run(() => make(P, 9)); change(P);
        run(() => make(P, 40)); run(() => Object.keys(make(P, 3))); run(() => few(P, 9)); run(() => P(1, 2)); run(() => Object.keys(Reflect.construct(P, [1, 2], Array))); run(() => Object.getPrototypeOf(make(P, 2)) === P.prototype);
        delete Object.prototype.y;
    }
    done("constructors");
    {
        class A { constructor(a) { this.a = a; this.target = new.target.name; } } class B extends A { b = 1; #c = 2; constructor(a) { super(a); this.d = this.#c; } } class C extends B { constructor(...all) { super(all.length); } }
        const make = new Function("A", "n", "let last; for (let i = 0; i < n; i++) last = new A(i, 1); return last;");
        for (const K of [A, B, C, A, C]) run(() => make(K, 30)); run(() => A(1)); run(() => make(() => 1, 3)); run(() => make(Map, 3)); run(() => make(5, 3)); run(() => make(A.bind(null, "bound"), 30)); run(() => make(new Proxy(A, {}), 30)); run(() => new Error("x", { cause: 1 }).cause);
        done("classes that are made");
    }
    // Literals.
    for (const body of ["r = { a, b, c: i };", "r = { a, a: b, b, a: i };", "r = { a: { a, b: { b } }, c: { a: i } };", "r = { a, get b() { return 7; }, c: i };", "r = { a, ...b, c: i };", "r = { a, ['k' + i]: b, c: i };", "r = { a, __proto__: { z: 1 }, c: i };", "r = { a, f() { return 1; }, c: i };", "r = { 1: a, 0: b, c: i };",
        "r = { a: a ? 1 : 2, b: b || 3, c: i };", "r = { a, b: i == 2 ? (() => { throw a; })() : 1, c: i };", "const o = { a, b }; o.c = i; delete o.a; o.a = 1; r = o;", "const o = { a, b }; Object.freeze(o); o.a = 5; r = o;", "const o = { a, b, c: 1 }; Object.defineProperty(o, 'b', { enumerable: false }); r = Object.keys(o);", "r = [r, { a, b }].map(x => x && x.a);", "r = { a, b: { a, b }.b, c: { a, b } }.c;",
        "const o = {}; o.a = a; o.b = b; r = o;", "const o = {}; o.b = b; o.a = a; r = [o, { a, b }];"]) {
        const known = [[1, 2], [3, 4]];
        attempt(["a", "b"], loop(body), known, ["s", { q: 1 }], [1.5, null], [[1], undefined]);
        litter();
        attempt(["a", "b"], "let all = []; for (let i = 0; i < 50; i++) { let r; " + body + " all.push(r); } return all.length + JSON.stringify(all).length + JSON.stringify(all[49]) + JSON.stringify(all[0]);", known);
    }
    run(() => { Object.defineProperty(Object.prototype, "a", { set(v) { note("never"); }, configurable: true }); try { let r; for (let i = 0; i < 20; i++) r = { a: i, b: 1 }; return r; } finally { delete Object.prototype.a; } });
    done("literals");
    // Loops: what is in registers there, and what a variable is when it begins.
    const loops = ["let s = a; for (let i = 0; i < n; i++) s = s + i; return s;", "let s = a, t = b; for (let i = 0; i < n; i++) { const u = s; s = t; t = u; } return [s, t];", "let s = a, t = b, u = 1, v = 2; for (let i = 0; i < n; i++) { const w = s; s = t; t = u; u = v; v = w; } return [s, t, u, v];",
        "let s = a; for (let i = 0; i < n; i++) { if (i % 3 == 0) continue; if (i > 20) break; s += b; } return s;", "let s = 0, i = 0; do { s += a; i++; } while (i < n); return s;", "let s = a, i = 0; while (true) { if (i++ >= n) return s; s = i & 1 ? s * 0.5 : s + 1; }", "let s = 0; for (let i = 0; i < n; i++) for (let j = 0; j < 4; j++) for (let k = a; k < 3; k++) s += i * j - k; return s;",
        "let last; for (let i = 0; i < n; i++) last = i; return last;", "let last = a; for (let i = 0; i < n; i++) { if (i == 7) last = b; if (i == 9) last = a; } return last;", "let c = 1, d = 2, e = 3, f = 4, g = 5, h = 6, j = 7, k = 8, l = 9, m = 10; for (let i = 0; i < n; i++) { c += d; d ^= e; e += f; f -= g; g += h | 1; h ^= j; j += k; k -= l; l += m; m ^= c; c &= 65535; g &= 1023; j &= 4095; l &= 255; e &= 4095; } return [c, d, e, f, g, h, j, k, l, m, a];",
        "let c = .1, d = .2, e = .3, f = .4, g = .5, h = .6, j = .7, k = .8, l = .9, m = 1.5, o = 2.5, p = 3.5; for (let i = 0; i < n; i++) { c += d * e; d = f - g; e = h * .5 + j; f = k - l; g = m * .25; h = o - p; j = c * .5; k = d + e; l = f; m = g + 1; o = h; p = j - a; } return [c, d, e, f, g, h, j, k, l, m, o, p];",
        "let s = a; const f = []; for (let i = 0; i < n; i++) { f.push(() => s + i); s = s + 1; } return f.map(x => x()).join();", "let s = 0; for (let i = 0; i < n; i++) { try { if (i == 5) throw i; s += i; } catch (x) { s -= x; } finally { s += 1; } } return [s, a];", "let s = 0, t = new Uint8Array(8); for (let i = 0; i < n; i++) { s += t[i & 7]; t[i & 7] = i; if (i == 11) t = new Float64Array(8).fill(.5); if (i == 15) t = [1, 2, 3]; if (i == 19) t = 'text'; } return [s, a];",
        "let s = a; for (let i = 0; i < n; i++) { s = -s; } return s;", "let s = 1; for (let i = n; i > 0; i--) s = s * a % 1000; return s;", "arguments[0] = 9; let s = 0; for (let i = 0; i < n; i++) { s += a; arguments[0]++; } return s;", "for (let i = 0; i < n; i++) { a = i; b = a + .5; } return [a, b];", "let s = 2147483600; for (let i = 0; i < n; i++) s += 10; return s;", "let x = a, y = 0; for (let i = 0; i < n; i++) { y = x; x = y + 1; if (x > 1e9) x = 'big'; } return [x, y];",
        "outer: for (let i = 0; i < n; i++) { for (let j = 0; ; j++) { if (j > i) continue outer; if (i + j > 30) break outer; a += j; } } return a;"];
    const starts = [0, 5, -0, 0.5, "s", null, undefined, true, 3n, 2147483647, NaN, { valueOf: () => 2 }];
    for (const body of loops) for (const first of [0, 1.5, "t"]) {
        const work = new Function("a", "b", "n", body);
        for (const start of [first, first, ...starts, first]) for (const count of [0, 1, 30]) { run(() => work(start, 1, count)); run(() => work(1, start, count)); }
    }
    done("loops");
    // The rest of a division.
    for (const a of [5, -5, 0, -0, 7.5, -7.5, 1e10, -1e10, 4294967296, 9007199254740991, 9007199254740992, 1e17, 9223372036854775807, 1e300, NaN, Infinity, -Infinity]) for (const b of [3, -3, 1, -1, 0, -0, .5, 2.5, 1e10, 9007199254740992, 1e300, NaN, Infinity]) attempt(["a", "b"], loop("r = a % b;"), [[1e10, 7], [2.5, 2]], [a, b], [b, a]);
    done("rests");
    // Functions that QuickJS's own call.
    const list = Array.from({ length: 60 }, (_, i) => i * 7919 % 101 - 50);
    for (const call of ["l.map(f)", "l.filter(f)", "l.reduce(f)", "l.reduceRight(f, 1)", "l.forEach(f)", "l.some(f)", "l.every(f)", "l.find(f)", "l.findLast(f)", "l.flatMap(f)", "[...l].sort(f)", "Array.from(l, f)", "'a1b2c3'.replace(/\\d/g, f)", "new Map(l.map(x => [x, x])).forEach(f)", "Float64Array.from(l).map(f)", "Int8Array.from(l).sort(f)"])
        for (const f of ["x => x + 1", "(x, y) => x - y", "(x, y) => y - x", "(x, y) => x > y ? 1 : -1", "x => { x = 5; return x; }", "function (x) { return arguments.length + (this === undefined ? 1 : 2); }", "function (x, y) { 'use strict'; x = this; return y; }", "(x, y, z, w) => w === undefined ? z && z.length : w", "x => { if (x == 7) throw 'seven'; return x & 1; }", "(x, y = 3) => x * y", "(...all) => all.length", "x => { const g = () => x; x = 1; return g(); }", "x => ({ x }).x", "(x, y) => 0", "(x, y) => NaN", "x => { l.length = 40; return x; }", "async x => x"])
            { const work = new Function("l", `const f = ${f}; return ${call};`); for (let turn = 0; turn < 3; turn++) run(() => work([...list])); }
    done("callbacks");
    for (const values of [[3, 1, 2], [.5, -0, 0, -1, 1e300, -1e300], [NaN, 1, 0], [5, undefined, 3], ["10", 9, 8], [1n, 0n], [Infinity, -Infinity, Infinity], [{ valueOf: () => 4 }, 3], [2147483647, -2147483648, 0]]) for (const f of [(a, b) => a - b, (a, b) => b - a]) {
        const many = Array.from({ length: 120 }, (_, i) => values[i * 7 % values.length]);
        run(() => many.sort(f)); run(() => values.sort(f)); delete many[60]; run(() => many.sort(f));
    }
    done("sorted numbers");
    // Characters.
    for (const text of ["word", "\u00e4\u00ff", "\u4e2d\ud83d\ude00", "", "x".repeat(300), "x".repeat(300).slice(5, 290)]) for (const place of [0, 1, 2, 3, -1, 289, 1e9, 0.5, "1", "length", NaN]) {
        attempt(["t", "p"], loop("r = [t[p], t.charAt(p), t.charCodeAt(p), t.codePointAt(p), t.at(p)];"), [["abc", 1]], [text, place]);
        attempt(["t", "p"], loop("let c = t[p]; c += 'z'; r = [c, t[p], t[p] === 'x'];"), [["abc", 1]], [text, place]);
    }
    done("characters");
    // Globals and what closures share, while it changes.
    globalThis.shared = { v: 1 };
    run(new Function("let s = 0; for (let i = 0; i < 40; i++) { const a = shared; shared = { v: i }; s += a.v + shared.v; if (i == 20) Object.defineProperty(globalThis, 'shared', { get() { return { v: 100 }; }, set(x) { }, configurable: true }); } return s;"));
    delete globalThis.shared;
    run(() => { let o = { v: 1 }; const f = () => o, g = x => { o = x; }; let s = 0; for (let i = 0; i < 40; i++) { const a = f(); g({ v: i }); s += a.v + f().v; } return s; });
    run(() => { let o = [1, 2]; const f = i => { const a = o; o = [i, a[0]]; return a[1] + o[1]; }; let s = 0; for (let i = 0; i < 60; i++) s += f(i); return s; });
    run(() => { const a = []; for (let i = 0; i < 100; i++) a.push({ i }, [i], "s" + i); a.push(); a.push(1, 2); Object.freeze(a); a.length; a.push(3); });
    run(() => { const a = [1]; Object.defineProperty(a, "length", { writable: false }); for (let i = 0; i < 5; i++) a.push(i); });
    done("shared");
}
{
    const out = [];
    class W { constructor() { this.t = ""; } put(x) { this.t += x; return this; } }
    for (let r = 0; r < 60; r++) {
      let s = "", u = s, old = []; for (let i = 0; i < 90; i++) { s += i; if (i % 17 == 0) old.push(s); if (i == 40) s += "\u4e2d"; if (i == 60) u = s; s = s + (i & 1 ? "\u00e4" : 1.5); if (i == 70) s += s; }
      out.push(s, u, old.join("|"));
      const w = new W, v = new W; let kept; for (let i = 0; i < 90; i++) { w.put("ab").put(i); if (i == 30) kept = w.t; v.t = w.t; if (i % 9 == 0) v.t += "x"; } out.push(w.t, v.t, kept);
      let c = "q"; const f = x => { c += x; return c; }; let h; for (let i = 0; i < 50; i++) { const k = f(i); if (i == 20) h = k; } out.push(c, h);
      const o = { k: "z", get g() { return this.k; }, set g(x) { this.k = x; } }; for (let i = 0; i < 50; i++) { o.g += i; o.k += "."; const m = { [o.k]: 1 }; if (i == 9) out.push(Object.keys(m)[0]); } out.push(o.k);
      const fz = Object.freeze({ k: "z" }); for (let i = 0; i < 30; i++) fz.k += i; out.push(fz.k);
      let key = "a", dict = {}; for (let i = 0; i < 40; i++) { dict[key] = i; key += "b"; } out.push(JSON.stringify(dict), key);
      let a = "x"; for (let i = 0; i < 40; i++) { const b = a; a = a + i; if (b.length >= a.length) out.push("WRONG"); if (i == 5) a = a + a; } out.push(a);
    }
    let big = ""; for (let i = 0; i < 200000; i++) big += "abc"; out.push(big.length, big.slice(-5), big.indexOf("cab", 300000));
    for (const one of out) note(one); done("text that grows");
    // Names and small arrays: what an object has, inherits, or answers itself; texts that are the same.
    const names = ["a", "b", "zz", "length", "0", "1", "constructor", "x" + "y", "", "-0", "1.5"], owners = [() => ({ a: 1, b: { c: 2 }, xy: 3 }), () => [4, 5], () => Object.create({ a: 6, get b() { return this.a; } }), () => new Proxy({ a: 7 }, {}), () => new Uint8Array(3), () => Object.freeze({ a: 8, b: 9 }), () => "text", () => class { static a = 1; }, () => (function () { return arguments; })(1, 2), () => ({ set a(v) { this.b = v; }, "": 5 })];
    for (const make of owners) for (const name of names) {
        attempt(["o", "k"], loop("r = [o[k], r]; r = r[0];"), [[{ a: 1 }, "a"]], [make(), name]);
        attempt(["o", "k", "s"], (name.length & 1 ? "'use strict'; " : "") + loop("o[k] = i; r = [o[k], s[k]];"), [[{ a: 1 }, "a", {}]], [make(), name, make()]);
        attempt(["o", "k"], loop("r = [k === 'a', k == 'xy', k !== '', k != o, k === k + ''];"), [["", "a"]], [make(), name]);
    }
    attempt(["n"], "let all = [], last; for (let i = 0; i < n; i++) { last = [i, [i, last && last[0]], []]; if (i % 7 == 0) { last.push(i, i, i); all.push(last); } if (i % 11 == 0) last.length = 1; if (i % 13 == 0) last.name = i; } return all;", [[5], [100]], [300]);
    done("names and small arrays");
    // Who called whom, if somebody asks deep down.
    { const where = () => new Error("here").stack.split("\n").map(l => l.trim().split(" (")[0]).join(";"), five = n => n ? five(n - 1) + "" : where(), six = n => { if (n > 90) throw new Error("deep"); return six(n + 1) + 1; }; class K { constructor(n) { this.s = n ? new K(n - 1).s : where(); } }
      for (let i = 0; i < 40; i++) { const s = [five(3), new K(2).s, [1].map(() => five(1))[0]].join("|"); if (i % 13 == 0) note(s); try { six(80); } catch (e) { if (i % 13 == 0) note(e.stack.split("\n").length); } } done("who called"); }
}
// Plain functions that are inside others: which one it is, what they share with those around them, and what they change.
{
    const run = work => { try { note(work()); } catch (error) { note(error && error.name ? error.name + ":" + error.message : error); } };
    const N = 2500;
    run(() => { const list = [() => 5, () => "x", () => null, () => 1.5, () => [1], x => x, (x, y) => y, function () { return this === undefined ? 1 : 2; }]; const out = []; for (let k = 0; k < 8 * N; k++) { const f = list[k / N | 0]; const v = f(k); if (k % 499 == 0) out.push(v); } return out; });
    run(() => { const list = [x => x + 1, x => x * 2, x => x + "s"]; let o = 0; for (let k = 0; k < N; k++) { const f = list[k % 3]; o += String(f(k)).length; } return o; });
    run(() => { let n = 0; const up = () => { n++; }, add = x => { n = n + x; return n; }; let o = 0; for (let k = 0; k < N; k++) { up(); o = (o + n + add(k) - n + n * add(1)) % 1000003; if (k == 2000) n = "t"; } return [typeof n, o]; });
    run(() => { let l = [0]; const set = x => { l = x; return l; }, get = () => l; let o = 0; for (let k = 0; k < N; k++) { const a = l, b = set([k]); o += a[0] + b[0] + get()[0] + l[0]; } return o; });
    run(() => { const at = (o, k) => o.v.w + k, deep = s => s.a.b.get(); class G { constructor(x) { this.x = x; } get() { return this.x; } } let o = 0; for (let k = 0; k < N; k++) { const s = { a: { b: new G(k) } }; if (k > 2000) s.a.b.get = () => 1; if (k == 2200) G.prototype.get = () => 7; o += at({ v: { w: k } }, 1) + deep(s); } return o; });
    run(() => { const bad = x => x.y.z; let o = 0; for (let k = 0; k < N; k++) { try { o += bad(k % 700 == 699 ? {} : { y: { z: 1 } }); } catch (e) { note(e.message + e.stack.split("\n").length); } } return o; });
    run(() => { const least = (a, b) => a < b ? a : b, clamp = (x, a, b) => { if (x < a) return a; if (x > b) return b; return x; }; let o = 0; for (let k = 0; k < N; k++) o += least(k, 100) + clamp(k * .5, 7, 300.25) + clamp(k, 0, 9); return o; });
    run(() => { let f = x => x; let o = 0; for (let k = 0; k < N; k++) { if (k == 1500) f = x => -x; if (k == 2400) f = 5; o += f(k); } return o; });
    globalThis.outside = x => x + 2; run(new Function("let o = 0; for (let k = 0; k < 2500; k++) { o += outside(k); if (k == 2000) outside = x => 1; } return o;")); delete globalThis.outside;
    run(() => [1, 2, 3, 4].reduce((a, b) => { if (b == 3) throw "three"; return a + b; })); run(() => Array.from({ length: 400 }, (_, i) => i).reduce((a, b, i, l) => { if (i == 200) l.length = 210; return [a && a[0] + b, l.length]; }));
    done("functions inside others");
}

// What scripts do with text: every kind of replacement with every kind of expression, split and join, the keys of a Map.
{
    const out = []; const run = f => { try { out.push(JSON.stringify(f())); } catch (e) { out.push(e.name + e.message); } };
    const texts = ["", "x1x2x3", "aaa", "The quick brown fox", "\u4e2dx1\ud83d\ude00x2", "a,b,,c", "x".repeat(40) + "1", "line1\nline2\r\n", "$1$&"], res = [/x(\d)/g, /x(\d)/, /a*/g, /a*?/g, /(\w)(\w)?/g, /(?:)/g, /(?:)/gu, /./gu, /./gs, /^/gm, /$/gm, /(a)|(b)|(c)/g, /(?<n>x)(\d)/g, /q/y, /x/gy, /\b/g, /(x)(\d)()()()()()()()()()/g, /X/gi, /(?=x)/g, /[\u4e2d]/g];
    const withs = ["$1y", "$$", "[$&]", "$`|", "$'|", "$0$2$3", "$10$11$01$00", "$", "$9", "", "\u4e2d$1", "$<n>", "plain", m => m + m, (...a) => a.length + ":" + a.slice(1).join(), () => undefined, () => ({ toString() { return "O"; } }), () => 5];
    for (const t of texts) for (const r of res) for (const w of withs) { run(() => t.replace(r, w)); run(() => r.lastIndex); if (r.global) run(() => t.replaceAll(r, w)); r.lastIndex = 0; }
    run(() => { const r = /x/g; return ["axbxc".replace(r, () => { r.lastIndex = 7; return "-"; }), r.lastIndex]; });
    run(() => { const r = /x/g; return ["axbxc".replace(r, () => { r.compile("b"); return "-"; }), String(r)]; });
    run(() => "axbxc".replace(/x/g, () => { throw new Error("no"); })); run(() => { const r = /x/g; r.exec = () => null; return "axb".replace(r, "y"); }); run(() => { const r = /x/; r.lastIndex = { valueOf() { out.push("asked"); return 1; } }; return "axb".replace(r, "y"); });
    run(() => { const e = RegExp.prototype.exec; RegExp.prototype.exec = function (s) { const m = e.call(this, s); if (m) m[0] = "zz"; return m; }; try { return "axbxc".replace(/x/, "[$&]"); } finally { RegExp.prototype.exec = e; } }); run(() => "axb".replace(Object.freeze(/x/g), "y")); class R extends RegExp { exec(s) { out.push("own"); return super.exec(s); } } run(() => "axb".replace(new R("x", "g"), "y"));
    for (const t of texts) for (const s of ["", ",", "x", "aa", /x/, /(x)(\d)?/, undefined, "\ud83d"]) for (const l of [undefined, 0, 2]) { run(() => t.split(s, l)); run(() => t.split(s, l).join("-")); }
    for (const l of [[1, "a", null, undefined, , "b"], ["\u4e2d", "a"], [["x", "y"], "z"], [{ toString() { l0.length = 1; return "t"; } }, "a", "b"], []]) { globalThis.l0 = l; for (const s of [undefined, "", "-", "\u4e2d", "ab"]) run(() => l.join(s)); run(() => l.toString()); }
    const m = new Map, o1 = {}, keys = [1, 1.0, -0, 0, "1", NaN, o1, {}, 1.5, 2 ** 31, 2147483647, true, null, undefined, "a", "a" + "", Symbol.iterator, 5n, 5, -1, 4294967295, "x".repeat(600) + "y"]; keys.forEach((k, i) => m.set(k, i)); for (let i = 0; i < 300; i++) m.set(i * .5, i); for (const k of [...keys, 7, 7.5, 149.5, 150, {}, "nope", "x".repeat(600) + "y", "x".repeat(600) + "z"]) { run(() => [m.get(k), m.has(k)]); } m.delete(1); run(() => [m.get(1), m.size]);
    const w = new WeakMap([[o1, 5]]); run(() => [w.get(o1), w.get({}), w.has(5)]);
    for (const one of out) note(one); done("text and expressions");
}

// The methods and characters of texts, where other things come, too, and where what texts inherit changes.
{
    const run = work => { try { note(work()); } catch (error) { note(error && error.name ? error.name + ":" + error.message : error); } };
    const other = { charCodeAt: x => x + .5, slice() { return "own"; }, length: 7, 0: "zero", toString() { return "q"; } }, kinds = ["text", other, "\u4e2dx", 5, "", String.prototype, new String("boxed"), "a" + "b".repeat(9000), Object.create(other), [1, 2], true];
    for (const mix of [k => 0, k => k & 1, k => k % 3, k => k > 300 ? k % kinds.length : 0]) for (const body of ["t.charCodeAt(k % 5)", "t.slice(1)", "t.length", "t[k % 5]", "t[0] === 't'", "t.nothing", "t.constructor === String", "typeof t.at", "t === 'text'", "t != ''", "t.length === 'text'.length"]) run(() => { const work = new Function("kinds", "mix", "n", `const out = []; for (let k = 0; k < n; k++) { const t = kinds[mix(k)]; let r; try { r = ${body}; } catch (e) { r = e.name; } if (k % 37 == 0 || k > n - 12) out.push(r); } return out;`); return [work(kinds, mix, 400), work(kinds, mix, 400)]; });
    const changes = [() => { String.prototype.charCodeAt = () => "new"; }, () => { delete String.prototype.charCodeAt; }, () => { Object.defineProperty(String.prototype, "charCodeAt", { get() { return () => "got"; }, configurable: true }); }, () => { for (let i = 0; i < 30; i++) String.prototype["m" + i] = i; }, () => { String.prototype.charCodeAt = 5; }], usual = Object.getOwnPropertyDescriptor(String.prototype, "charCodeAt");
    for (const change of changes) { run(() => { const work = new Function("t", "n", "f", "const out = []; for (let k = 0; k < n; k++) { if (k == 700) f(); const r = t.charCodeAt(k % 3); if (k % 99 == 0) out.push(r); } return out;"); return [work("abc", 900, change)]; }); Object.defineProperty(String.prototype, "charCodeAt", usual); }
    for (let i = 0; i < 30; i++) delete String.prototype["m" + i];
    run(() => { let n = 0; const f = () => { n++; }, g = () => n++, h = x => { x; }; let s = 0; for (let k = 0; k < 2500; k++) { f(); s += g(); h(k); } return [n, s]; });
    done("texts and others");
}

// Many kinds of objects take turns at a call whose method is inside, and then the method is another.
{
    const run = work => { try { note(work()); } catch (error) { note(error && error.name ? error.name + ":" + error.message : error); } };
    for (const kindCount of [1, 2, 3, 7, 14]) for (const turns of [1, 5, 50]) run(() => {
        const kinds = Array.from({ length: kindCount }, (_, i) => { const K = class { constructor(v) { for (let k = 0; k < i % 5; k++) this["f" + i + k] = k; this.v = v; } one(x) { return this.v + i; } two(x, y) { return x === y ? 1 : this.one(y); } }; return K; }), objects = kinds.map((K, i) => new K(i));
        const work = new Function("objects", "n", "turns", "let s = 0; for (let k = 0; k < n; k++) { const o = objects[(k / turns | 0) % objects.length]; s += o.two(k, k & 1) + o.one(1); } return s;"), out = [];
        for (let round = 0; round < 6; round++) { out.push(work(objects, 700, turns)); const o = objects[round % kindCount]; if (round & 1) o.one = () => 1000; else kinds[round % kindCount].prototype.one = function () { return this.v * 3; }; out.push(work(objects, 30, turns)); }
        return out;
    });
    done("many kinds");
}

// Small arrays whose place was another's before: made by [a, b], by rest arguments and by QuickJS's own, given back by machine code and by C.
{
    const f = (...a) => a, g = (...a) => { let s = 0; for (let i = 0; i < a.length; i++) s += a[i]; return s + a.length * 1000; }, h = (x, ...a) => [x, ...a, a.map(v => v + 1).join(), Array.isArray(a), a.indexOf(2), JSON.stringify(a), Object.keys(a).join()];
    let sum = 0;
    for (let i = 0; i < 3000; i++) {
        const p = [i, 1], q = f(i, 2, 3), r = h(1, 2, i), e = [], n = [[i], [[i, i]], "t" + i], { x, ...o } = { x: 1, y: i }; sum += p[0] + g(i, 1); q.push(4); e.push(i); e[1] = 5; n.length = i % 4;
        if (i % 300 === 7) { q.name = "own"; Object.freeze(p); note([p, q, r, e, n, o, q.name, Object.isFrozen(p), Object.isFrozen([1, 2]), [1, 2].name, f().length, f(1, 2, 3, 4, 5, 6, 7, 8, 9).length]); try { "use strict"; p.push(1); } catch (problem) { note(problem.message); } }
    }
    note(sum); done("small arrays again and again");
    // Numbers that call themselves: what is not whole, too large, too deep, or no longer itself.
    const run = work => { try { note(work()); } catch (error) { note(error && error.name ? error.name + ":" + error.message : error); } };
    const fib = n => n < 2 ? n : fib(n - 1) + fib(n - 2), fact = n => n <= 1 ? 1 : n * fact(n - 1), gcd = (a, b) => b === 0 ? a : gcd(b, a % b), ack = (m, n) => m === 0 ? n + 1 : n === 0 ? ack(m - 1, 1) : ack(m - 1, ack(m, n - 1)), tak = (x, y, z) => y >= x ? z : tak(tak(x - 1, y, z), tak(y - 1, z, x), tak(z - 1, x, y)), deep = n => n === 0 ? 0 : 1 + deep(n - 1), ever = n => ever(n + 1) + 1, zero = n => n <= 0 ? 0 : -1 * zero(n - 1), steps = (n, c) => { if (n === 1) return c; const next = (n & 1) !== 0 ? n * 3 + 1 : n >> 1; return steps(next, c + 1); };
    const looped = (n, d) => { let s = 0; for (let i = 0; i < n; i++) { if (i === 3) continue; s += d > 0 ? looped(i, d - 1) : i; } return s; }, early = n => { if (n < 0) return u; let u = 5; return n > 3 ? u : early(n + 1); }, few = (a, b) => a < 1 ? b : few(a - 1), kept = (n, m) => { const old = n; n = n - 1; return old < 1 ? m : old + kept(n, m) * 2 % 7; };
    for (let turn = 0; turn < 3; turn++) for (const work of [() => fib(18), () => fib(12.5), () => fib("9"), () => fact(10), () => fact(15), () => fact(25), () => gcd(1071, 462), () => gcd(-9, 6), () => gcd(9, 0.5), () => ack(2, 6), () => tak(9, 5, 2), () => deep(500), () => { try { return ever(0); } catch (e) { return e.name; } }, () => Object.is(zero(3), -0), () => steps(97, 0), () => steps(837799, 0), () => looped(6, 3), () => early(-1), () => early(1), () => few(4, 9), () => kept(9, 3), () => fib(undefined), () => fib(null), () => fib(), () => fib(5n), () => [1, 5, 9].map(fib)]) run(work);
    run(() => { let f = n => n < 2 ? n : f(n - 1) + f(n - 2); const own = f, out = [f(15)]; f = n => 100; out.push(own(15), f(3)); f = own; out.push(own(15)); return out; });
    globalThis.global = new Function("n", "return n < 2 ? n : global(n - 1) + global(n - 2);"); run(() => { const own = globalThis.global, out = [own(15), own(16)]; globalThis.global = () => 1; out.push(own(15)); delete globalThis.global; try { own(4); } catch (e) { out.push(e.name); } return out; });
    done("numbers that call themselves");
}

// A long function: what stops at its beginning goes on behind more than 32 KB of machine code.
{
    let body = "let c = text[at], sum = 0;\n";
    for (let index = 0; index < 1500; index++) body += `sum = (sum + at * ${index} ^ ${index * 7}) | 0; list[${index % 8}] = sum;\n`;
    const work = new Function("text", "at", "list", body + "return c + sum;"), list = [0, 0, 0, 0, 0, 0, 0, 0];
    for (let round = 0; round < 300; round++) work("abcdef", round % 6, list);
    for (const text of ["abcdef", "\u4e2d\u6587\u5b57\u4f53ab", "", "x"]) for (const at of [0, 2, 5, 9, -1]) note(work(text, at, list));
    done("a long function");
}
