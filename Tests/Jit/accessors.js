var out=[]; function say(){ out.push(Array.prototype.map.call(arguments,String).join(' ')); }
function attempt(n,f){ try{ say(n,f()); }catch(e){ say(n,'threw',e&&e.message!==undefined?e.name+':'+e.message:e); } }
class P{ constructor(v){this._v=v;this.n=0;} get v(){return this._v;} set v(x){this._v=x;this.n++;} get obj(){return this;} get str(){return 's'+this._v;} get half(){return this._v/2;}
 set odd(x){ if(x&1) this._v=x; else return 77; } get bad(){ if(this._v>150) throw new Error('bad'+this._v); return 1; } set thrower(x){ if(x>150) throw new TypeError('set'+x); this._v=x; } }
class Q extends P{ constructor(v){super(v);this.extra=1;} get v(){return super.v+1;} set v(x){super.v=x*2;} }
class R extends P{ constructor(v){super(v);this.a=1;this.b=2;} }
function loop(o,n){ let s=0; for(let i=0;i<n;i++){ o.v=i; s+=o.v; } return s; }
function kinds(list,n){ let s=0; for(let i=0;i<n;i++){ const o=list[i%list.length]; o.v=i; s+=o.v+o.n; } return s; }
function chain(o,n){ let s=0; for(let i=0;i<n;i++) s+=o.obj.obj.v+o.half; return s; }
function text(o,n){ let s=0; for(let i=0;i<n;i++){ o.v='x'+i; s+=o.str.length; } return s+o.str; }
function odd(o,n){ let r=[]; for(let i=0;i<n;i++){ const z=(o.odd=i); if(i%50==0) r.push(z,o._v); } return r; }
function bad(o,n){ let s=0,i=0; try{ for(;i<n;i++){ o._v=i; s+=o.bad; } }catch(e){ return e.message+' '+i+' '+s; } return s; }
function thrower(o,n){ let i=0; try{ for(;i<n;i++) o.thrower=i; }catch(e){ return e.message+' '+i+' '+o._v; } return i; }
for(let round=0;round<4;round++){
 attempt('loop',()=>loop(new P(1),300)); attempt('Q',()=>loop(new Q(1),300)); attempt('kinds',()=>kinds([new P(1),new Q(2),new R(3)],600));
 attempt('chain',()=>chain(new P(3),300)); attempt('text',()=>text(new P('a'),300)); attempt('odd',()=>odd(new P(5),300)); attempt('bad',()=>bad(new P(5),300)); attempt('thrower',()=>thrower(new P(5),300));
 attempt('own',()=>{ const o={_v:1,get v(){return this._v*3;},set v(x){this._v=x;}}; return loop(o,300); });
 attempt('noset',()=>{ const o={get v(){return 4;}}; return loop(o,300); });
 attempt('strict noset',()=>{ 'use strict'; const o={get v(){return 4;}}; let i=0; try{ for(;i<300;i++){ if(i>200) o.v=1; i+=o.v-4; } }catch(e){return e.name+i;} });
 attempt('noget',()=>{ const o={set v(x){this.q=x;}}; return loop(o,300)+' '+o.q; });
}
// changed while it runs
function change(o,n,when,how){ let s=0; for(let i=0;i<n;i++){ if(i===when) how(o); s+=o.v; o.v=i; } return s; }
for(const how of [
 o=>Object.defineProperty(P.prototype,'v',{get(){return 9;},set(x){this._v=-x;},configurable:true}),
 o=>Object.defineProperty(o,'v',{value:5,writable:true,configurable:true}), o=>{ delete P.prototype.v; }, o=>Object.setPrototypeOf(o,{get v(){return 100;},set v(x){}}),
 o=>{ o.more=1; }, o=>Object.freeze(o), o=>Object.defineProperty(P.prototype,'v',{get:undefined}) ]){
 const kept=Object.getOwnPropertyDescriptor(P.prototype,'v'); attempt('change',()=>change(new P(2),400,250,how)); if(kept) Object.defineProperty(P.prototype,'v',{...kept,configurable:true});
}
// getter that replaces itself, and its object dying meanwhile
attempt('lazy',()=>{ function get(o){ let s=0; for(let i=0;i<300;i++){ s+=o.l; if(i==200) o={get l(){ Object.defineProperty(this,'l',{value:3}); return 1; }}; } return s; } return get({get l(){return 2;}}); });
attempt('dies',()=>{ let s=0; function make(i){ return {i,get me(){ return [this.i]; }}; } for(let i=0;i<400;i++) s+=make(i).me[0]; return s; });
attempt('recursive',()=>{ const o={d:0,get deep(){ return this.d++<5?this.deep+1:0; }}; let s=0; for(let i=0;i<300;i++){ o.d=0; s+=o.deep; } return s; });
attempt('overflow',()=>{ const o={get x(){return this.x;}}; try{ return o.x; }catch(e){ return e.name; } });
// conditions
function cond(list){ let r=0; for(let k=0;k<80;k++) for(const x of list){ if(x) r+=1; if(!x) r+=10; r+=x?100:1000; while(x){ r++; break; } } return r; }
for(let round=0;round<2;round++) attempt('cond',()=>[cond([{},[],()=>1]),cond([{},null,undefined,0,1,true,false]),cond([{},'',"a",0.5,NaN,-0,1n,0n,Symbol()])]);
attempt('fresh',()=>{ let r=0; for(let i=0;i<500;i++) if(i%3?{i}:null) r++; return r; });
// growing
function grow(n,f){ const a=[]; for(let i=0;i<n;i++) f(a,i); return a.length+':'+a[0]+a[n>>1]+a[n-1]; }
for(let round=0;round<3;round++) for(const f of [(a,i)=>a.push(i),(a,i)=>{a[i]=i;},(a,i)=>{a[i]='t'+i;},(a,i)=>a.push({}),(a,i)=>{a[a.length]=i+.5;}]) attempt('grow',()=>grow(1000,f));
function fill(a,n){ for(let i=0;i<n;i++) a[i]=i*2; return a; }
attempt('fill',()=>fill([],500).length); attempt('frozen',()=>fill(Object.freeze([1]),300)); attempt('sealed',()=>fill(Object.preventExtensions([1,2]),300)); attempt('locked',()=>{ const a=[1]; Object.defineProperty(a,'length',{writable:false}); return fill(a,300); });
attempt('push locked',()=>{ const a=[]; let i=0; try{ for(;i<300;i++){ if(i==200) Object.defineProperty(a,'length',{writable:false}); a.push(i); } }catch(e){ return e.name+i+a.length; } });
attempt('proto setter',()=>{ const a=[]; let n=0; Object.defineProperty(Array.prototype,'260',{set(x){n=x;},get(){return 'p';},configurable:true}); try{ fill(a,300); return n+' '+a.length+a[260]; } finally{ delete Array.prototype[260]; } });
// split and join
const texts=['',',',',,','a','a,b',',a','a,','a,b,c'.repeat(50),'a\u1234,b','é,ü','x'.repeat(300)+','+'y'.repeat(9)], seps=[',','','a','\u1234','é','a,','\u0000',undefined,/,/];
for(const t of texts) for(const s of seps) for(const lim of [undefined,0,1,2,4294967295,-1]) attempt('split',()=>JSON.stringify(t.split(s,lim)));
const lists=[[],[1],[1,2],['a','b',''],['',''],[1,-5,2147483647,-2147483648],[1.5,2],['a',null,undefined,true],['\u1234','b'],['é','ü'],[,1],[[1,2],[3]],['x'.repeat(100),'y'],[{toString(){return 'o';}},1]];
for(const l of lists) for(const s of [undefined,'',',',', ','\u1234','é',null,5]) attempt('join',()=>JSON.stringify(l.join(s)));
attempt('subclass',()=>{ class L extends Array{} const l=L.from(['a','b']); l[Symbol.iterator]=1; return l.join('-')+[1,2].toString()+Array.prototype.join.call({length:2,0:'q',1:3},'+'); });
print=typeof print=='function'?print:console.log; console.log(out.length); console.log(out.join('\n'));
// what a Map has
out.length = 0;
function getAll(m, keys) { const r = []; for (let turn = 0; turn < 3; turn++) for (const k of keys) r.push(String(m.get(k))); return r.join(); }
{
    const o = {}, y = Symbol('y'), long = 'k'.repeat(40), m = new Map([[0, 'zero'], [1, 'one'], [1.5, 'half'], [NaN, 'nan'], [-7, 'minus'], ['1', 'text one'], ['', 'empty'], [long, 'long'], ['\u1234', 'wide'], [o, 'object'], [y, 'symbol'], [null, 'null'], [undefined, 'undefined'], [true, 'yes'], [5n, 'big'], [2 ** 31, 'far'], [3.0, 'three']]);
    const keys = [0, -0, 1, 1.5, NaN, -7, '1', '' + 1, '', 'k'.repeat(39) + 'k', '\u1234', 'none', 99, o, {}, y, null, undefined, true, false, 5n, 2 ** 31, 6 / 2, 0.5 + 0.5, ['a', 'b'].join('')];
    attempt('map', () => getAll(m, keys));
    attempt('map ropes', () => { let k = ''; for (let i = 0; i < 40; i++) k += 'k'; return getAll(m, [k, k + '']); });
    attempt('map deleted', () => { m.delete(1); m.delete(long); m.set(1.5, 'new'); return getAll(m, keys); });
    attempt('map many', () => { const n = new Map(); let s = 0; for (let i = 0; i < 3000; i++) { n.set(i, i); n.set('t' + i, -i); if (i % 3 === 0) n.delete(i >> 1); s += (n.get(i >> 2) || 0) + (n.get('t' + (i >> 2)) || 0) * 2; } return s + ' ' + n.size; });
    attempt('map empty', () => getAll(new Map(), keys));
}
console.log(out.join('\n'));
// what an array's methods call
out.length = 0;
{
    const list = (n, f = i => i) => { const a = []; for (let i = 0; i < n; i++) a.push(f(i)); return a; };
    const same = (name, f) => { for (let turn = 0; turn < 5; turn++) attempt(name, f); };
    const add = (x, y) => x + y, half = x => x / 2, odd = x => x & 1, twice = x => x + x, all = x => x < 5000, none = x => x > 5000;
    same('kinds', () => { const a = list(300); let s = 0; a.forEach(x => { s += x; }); a.forEach((x, i, l) => { s += i + l.length; }); return [s, a.map(half).join(), a.filter(odd).length, a.reduce(add), a.reduce(add, ''), a.every(all), a.some(none), a.every(odd), a.some(odd)]; });
    same('texts', () => { const a = list(200, i => 't' + i); return [a.map(twice).join('').length, a.filter(x => x.length > 2).join(), a.reduce(add, '')]; });
    same('objects', () => { const a = list(200, i => ({ i })); return [a.map(o => o.i).length, a.filter(o => o.i % 3 === 0).length, a.reduce((s, o) => s + o.i, 0), a.map(o => ({ j: o.i })).pop().j]; });
    same('changed kind', () => { const a = list(300); a[200] = 'x'; a[250] = null; a[260] = undefined; a[270] = 1.5; return [a.map(twice).join(), a.reduce(add, 0), a.filter(x => x !== undefined).length]; });
    same('holes', () => { const a = list(300); let n = 0; delete a[100]; a.forEach(() => { n++; }); const m = a.map(half); return [n, m.length, 100 in m, 101 in m, a.filter(() => true).length]; });
    same('becomes a hole', () => { const a = list(300); let n = 0; const m = a.map((x, i, l) => { if (i === 150) { delete l[200]; } n++; return x; }); return [n, m.length, 199 in m, 200 in m, 201 in m, m[201]]; });
    same('hole of a prototype', () => { const a = list(300); try { let r = a.map((x, i, l) => { if (i === 150) { delete l[200]; Array.prototype[200] = 'from there'; } return x; }); return [r[200], r.length]; } finally { delete Array.prototype[200]; } });
    same('getter', () => { const a = list(300); let gets = 0; const f = (x, i, l) => { if (i === 90) Object.defineProperty(l, 120, { get() { gets++; return undefined; }, configurable: true, enumerable: true }); return x; }; const r = a.map(f); return [gets, 120 in r, r[120], r.length]; });
    same('shorter', () => { const a = list(300); let n = 0; a.forEach((x, i, l) => { n++; if (i === 70) l.length = 100; }); const b = list(300), m = b.map((x, i, l) => { if (i === 70) l.length = 100; return x; }); return [n, m.length, 99 in m, 100 in m]; });
    same('longer', () => { const a = list(300); let n = 0; a.forEach((x, i, l) => { n++; if (i < 200) l.push(1); }); return [n, a.length, list(200).filter((x, i, l) => { l.push(x); return true; }).length]; });
    same('throws', () => { const a = list(300); let n = 0; const r = []; for (const m of ['forEach', 'map', 'filter', 'every', 'some']) try { a[m](x => { n++; if (x === 222) throw new Error('at ' + x); return m === 'every'; }); } catch (e) { r.push(e.message, n); } try { a.reduce((s, x) => { if (x === 222) throw new Error('sum ' + s); return s + x; }, 0); } catch (e) { r.push(e.message); } return r; });
    same('stack', () => { const a = list(300); let where = ''; function finds(x) { if (x === 250) where = new Error('e').stack; return x; } a.map(finds); a.reduce((s, x) => { if (x === 250) where += new Error('f').stack; return s; }, 0); return where.replace(/\(.*?\)/g, '').replace(/\s+/g, ' ') + where.includes('undefined'); });
    same('this', () => { const o = { k: 3 }; let seen; list(300).forEach(function (x) { 'use strict'; seen = this; }); return [seen === undefined, list(300).map(function (x) { return x * this.k; }, o)[299], list(300).filter(function () { return this === globalThis; }).length]; });
    same('arguments', () => { let n = 0; list(300).forEach(function () { n += arguments.length + arguments[1]; }); return n; });
    same('nested', () => { const a = list(60, i => list(60, j => i * j)); return [a.map(r => r.reduce(add, 0)).reduce(add, 0), a.filter(r => r.some(x => x === 59)).length, a.map(r => r.map(half).filter(odd).length).join()]; });
    same('itself', () => { const f = (x, i, l) => l.length > 40 && i === 0 ? l.slice(0, l.length >> 1).map(f).length : x; return list(300).map(f).reduce(add, 0); });
    same('many functions', () => { let s = 0; for (let i = 0; i < 50; i++) { const f = new Function('x', 'return x + ' + i); for (let k = 0; k < 3; k++) s += list(80).map(f).reduce(add, 0); } return s; });
    same('closures', () => { const r = []; for (let k = 0; k < 8; k++) { let c = 0; const f = x => { c += x * k; return c; }; list(100).forEach(f); r.push(c, list(100).map(f)[99]); } return r; });
    same('species', () => { class L extends Array { } const l = L.from(list(300)), m = l.map(half), k = l.filter(odd); return [m instanceof L, m.length, k instanceof L, k.length, k[149]]; });
    same('seen while it is made', () => { let made; class S { static get [Symbol.species]() { return function (n) { return made = new Array(n); }; } } const a = list(300); a.constructor = S; let seen = []; a.map((x, i) => { if (i % 100 === 99) seen.push(i in made, i - 1 in made, made.length); return x; }); a.filter((x, i) => { if (i % 100 === 99) seen.push(made.length); return true; }); return seen; });
    same('constant', () => { const a = Object.freeze(list(300)); return [a.map(twice).length, a.reduce(add), Object.isFrozen(a.map(twice))]; });
    same('setters', () => { Object.defineProperty(Array.prototype, 50, { set() { throw new Error('set'); }, configurable: true }); try { return [list(40).concat(list(100).slice(60)).map(half).length, list(48).map(twice).join()]; } finally { delete Array.prototype[50]; } });
    same('big sums', () => [list(200, i => 2 ** 30).reduce(add), list(200, i => i & 1 ? -0 : 0).map(x => -x).map(x => 1 / x).slice(100, 104)]);
}
console.log(out.join('\n'));
// undefined and null
out.length = 0;
function nothing(x) { let r = 0; for (let i = 0; i < 50; i++) { if (x === undefined) r += 1; if (x !== null) r += 2; if (undefined !== x) r += 4; if (null === x) r += 8; const a = x === null, b = undefined === x; r += a * 16 + b * 32; if ({ x }.x === undefined) r += 64; if ([x][0] !== null) r += 128; if (undefined === undefined) r += 256; if (null === undefined) r += 512; } return r; }
for (let turn = 0; turn < 3; turn++) for (const x of [undefined, null, 0, 1, -0, NaN, 1.5, '', 'x', true, false, {}, [], () => 1, Symbol(), 1n, 2n ** 70n, 'r'.repeat(300) + turn]) attempt('nothing', () => nothing(x));
console.log(out.join('\n'));
