// under a limit, what was kept has to make room for something else
const L = n => { let l = null; for (let i = 0; i < n; i++) l = { v: i, next: l }; let s = 0; for (; l; l = l.next) s += l.v; return s; };
const say = (n, f) => { try { console.log(n, f()); } catch (e) { console.log(n, 'threw', String(e)); } };
for (let r = 0; r < 4; r++) {
    say('list', () => L(200000));
    say('texts', () => { const a = []; for (let i = 0; i < 300; i++) a.push('x'.repeat(100000) + i); return a.length; });
    say('list', () => L(200000));
    say('bytes', () => new Uint8Array(30 << 20).length);
    say('list', () => L(200000));
    say('grows', () => { const a = []; for (let i = 0; i < 1000000; i++) a[i] = i; return a.length; });
    say('list', () => L(200000));
    say('other size', () => { const a = []; for (let i = 0; i < 80000; i++) a.push({ a: i, b: i, c: i, d: i, e: i }); return a.length; });
}
