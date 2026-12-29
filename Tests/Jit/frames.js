// A game: each picture makes thousands of objects of many shapes, and none is left when the next begins. The code for them has to stay, and to be right.
const N = 700; let src = '';
for (let i = 0; i < N; i++) src += `function part${i}(k) { const r = { a${i}: k, b${i}: k + 1, c: ${i} }; const q = { at: r, n${i % 90}: k }; q.late${i % 40} = k; return r.a${i} + r.b${i} + q.at.c + q.late${i % 40}; }\n`;
src += 'function frame(k) { let s = 0; const before = { aboard: k & 1, delivered: k, state: k & 3 }, e = { type: "x", k }; e.extra = before;' + Array.from({ length: N }, (_, i) => `s += part${i}(k);`).join('') + ' return s + before.aboard + before.delivered + e.extra.state + e.k; } globalThis.frame = frame;';
(0, eval)(src);
let s = 0;
for (let k = 0; k < 400; k++) { s += frame(k); if (k % 40 === 39) console.log("frames", k, s); }
