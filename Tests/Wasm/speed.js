// How long some usual things take.
const bytes = readFile(given[0] ?? ".build/wasm/speed.wasm"), { exports } = new WebAssembly.Instance(new WebAssembly.Module(bytes));
const time = (name, ...values) => { let least = 1e9, sum; for (let turn = 0; turn < 3; turn++) { const from = now(); sum = exports[name](...values); least = Math.min(least, now() - from); } console.log(name, least.toFixed(2), sum); };
time("fib", 27); time("sieve", 300000); time("matrix", 60); time("hash", 200000); time("calls", 1000000); time("indirect", 1000000);
