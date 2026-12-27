// Calls what each random program has, several times, and says what came of it.
const values = { 0: [0, 1, -1, 77, 65536, -2147483648], 1: [0n, 1n, -1n, 1234567890123n], 2: [0, -0, 1.5, NaN, -1e30, Infinity] };
for (const path of given) {
    const said = []; let inside = 0;
    const own = new WebAssembly.Instance(new WebAssembly.Module(readFile(path)), { e: { host(a, b) { said.push(a, b); }, back(a) { if (inside || a & 3) return a + 1; inside++; try { return Number(BigInt.asIntN(32, BigInt(Math.trunc(Number(call(0, a))) || 0))); } finally { inside--; } } } }).exports;
    const types = readText(path.replace(/wasm$/, "wat")).match(/\(type \$t\d+ \(func [^\n]*/g).map(line => (line.match(/\(param ([^)]*)\)/)?.[1] ?? "").split(" ").filter(Boolean));
    const call = (index, turn) => own["f" + index](...types[index].map((type, place) => { const kind = type === "i32" ? 0 : type === "i64" ? 1 : 2, list = values[kind]; return list[Math.abs(turn + place * 7) % list.length]; }));
    for (let turn = 0; turn < 7; turn++) for (let index = 0; own["f" + index]; index++) {
        own.fuel.value = 300; let text;
        try { const value = call(index, turn); text = Object.is(value, -0) ? "-0" : String(value); } catch (problem) { text = problem.name + ": " + problem.message; }
        const words = new Int32Array(own.memory.buffer); let sum = words.length; for (let at = 0; at < words.length; at++) if (words[at]) sum = Math.imul(sum ^ words[at], 16777619) + at | 0;
        console.log(path.replace(/.*\//, ""), index, turn, text, sum, [0, 1, 2, 3].map(g => String(own["g" + g].value)).join(), own.fuel.value, said.splice(0).join());
    }
}
