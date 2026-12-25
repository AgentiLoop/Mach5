// How long different kinds of work take, in milliseconds (Tests/jit.sh speed).
function time(name, work) { let best = 1e9; for (let i = 0; i < 5; i++) { const s = now(); work(); best = Math.min(best, now() - s); } console.log(name.padEnd(10), best.toFixed(1)); }
time("calls", () => { const f = n => n < 2 ? n : f(n - 1) + f(n - 2); f(29); });
time("loops", () => { let s = 0; for (let i = 0; i < 1e7; i++) s = (s + i * 3) & 0xffffff; });
time("floats", () => { let s = 0; for (let i = 1; i < 5e6; i++) s += Math.sqrt(i) / i; });
time("objects", () => { let l = null; for (let i = 0; i < 1e6; i++) l = { v: i, next: l }; let s = 0; for (; l; l = l.next) s += l.v; });
time("arrays", () => { const a = []; for (let i = 0; i < 1e6; i++) a.push(i * 7919 % 1000003); a.map(x => x + 1).filter(x => x & 1).reduce((x, y) => x + y, 0); });
time("sort", () => { const a = []; for (let i = 0; i < 2e5; i++) a.push(i * 7919 % 1000003); a.sort((x, y) => x - y); });
time("strings", () => { let s = ""; for (let i = 0; i < 3e5; i++) s += i; s.split("1").join("x").replace(/x(\d)/g, "$1y"); });
time("sieve", () => { const n = 2e6, a = new Uint8Array(n); let c = 0; for (let i = 2; i < n; i++) { if (!a[i]) { c++; for (let j = i * 2; j < n; j += i) a[j] = 1; } } if (c !== 148933) throw c; });
time("matrix", () => { const n = 120, m = () => Array.from({ length: n }, (_, i) => Array.from({ length: n }, (_, j) => i * j % 7 + 0.5)), a = m(), b = m(), c = m(); for (let i = 0; i < n; i++) for (let j = 0; j < n; j++) { let s = 0; for (let k = 0; k < n; k++) s += a[i][k] * b[k][j]; c[i][j] = s; } });
class P { constructor(x, y) { this.x = x; this.y = y; } add(o) { return new P(this.x + o.x, this.y + o.y); } len() { return this.x * this.x + this.y * this.y; } }
time("classes", () => { let p = new P(0, 0), d = new P(1, 2), s = 0; for (let i = 0; i < 5e5; i++) { p = p.add(d); s += p.len() % 7; } });
time("nbody", () => { const b = [0, 1, 2, 3, 4].map(i => ({ x: i, y: i * 2, z: 1, vx: 0, vy: 0, vz: 0, m: 1 + i })); for (let t = 0; t < 20000; t++) { for (let i = 0; i < 5; i++) for (let j = i + 1; j < 5; j++) { const p = b[i], q = b[j], dx = p.x - q.x, dy = p.y - q.y, dz = p.z - q.z, d = dx * dx + dy * dy + dz * dz + 0.01, f = 0.001 / (d * Math.sqrt(d)); p.vx -= dx * q.m * f; p.vy -= dy * q.m * f; q.vx += dx * p.m * f; q.vy += dy * p.m * f; } for (const p of b) { p.x += p.vx * 0.001; p.y += p.vy * 0.001; } } });
