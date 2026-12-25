#!/usr/bin/env python3
"""Random programs with values of every kind where the JIT expects others: fuzz.py FOLDER FIRST COUNT

Each is run by FOLDER/plain and FOLDER/jit, which must print the same. One that does not is kept in FOLDER."""
import os
import random
import subprocess
import sys

folder, seed0, count = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
V=["0","1","-1","2","7","-0","0.5","-2.5","1e10","2147483647","-2147483648","2147483648","4294967295","NaN","Infinity","-Infinity","1e300","'5'","'ab'","''","null","undefined","true","false","3n","[1,2,3]","{v:1}","1.5e-9","65536","46341","{valueOf(){return 3}}","{valueOf(){return 2.5}}","{toString(){return 'q'}}"]
N=V[:17]
def make(r):
    names=["a","b","c","d"]; nums=r.random()<.6
    def lit(): return r.choice(N if nums or r.random()<.6 else V)
    def ex(d=0):
        k=r.randrange(24) if d<4 else r.randrange(4)
        if k<2: return r.choice(names)
        if k==2: return "i"
        if k==3: return "("+lit()+")"
        if k<11: return "(%s %s %s)"%(ex(d+1),r.choice("+ - * / % + - * & | ^ << >> >>>".split()),ex(d+1))
        if k<14: return "(%s %s %s)"%(ex(d+1),r.choice("< <= > >= == != === !==".split()),ex(d+1))
        if k==14: return "(%s%s)"%(r.choice(["-","+","~","!"]),ex(d+1))
        if k==15: return "(%s ? %s : %s)"%(ex(d+1),ex(d+1),ex(d+1))
        if k==16: return "%s[%s]"%(r.choice(["arr","u8","i16","f64","f32","i32","u32","c8"]),r.choice(["i","i&7","(i>>1)",ex(d+1)]))
        if k==17: return "o.%s"%r.choice("xyzw")
        if k==18: return "(%s%s)"%(r.choice(names),r.choice(["++","--"]))
        if k==19: return "(%s%s)"%(r.choice(["++","--"]),r.choice(names+["o.x","arr[i&3]"]))
        if k==20: return "h(%s,%s)"%(ex(d+1),ex(d+1))
        if k==21: return "(%s %s %s)"%(ex(d+1),r.choice(["&&","||","??"]),ex(d+1))
        if k==22: return r.choice(["Math.floor","Math.sqrt","Math.abs","g","typeof","cl"])+"(%s)"%ex(d+1)
        return "(%s,%s)"%(ex(d+1),ex(d+1))
    def st(d=0):
        k=r.randrange(16)
        if k<4: return "%s %s %s;"%(r.choice(names),r.choice(["=","+=","-=","*=","|=","&=","=","="]),ex())
        if k==4 and d<2: return "if (%s) { %s } else { %s }"%(ex(),st(d+1),st(d+1))
        if k==5: return "o.%s = %s;"%(r.choice("xyzw"),ex())
        if k==6: return "%s[%s] = %s;"%(r.choice(["arr","u8","i16","f64","f32","i32","u32","c8"]),r.choice(["i","i&7",ex(3)]),ex())
        if k==7 and d<2:
            v="jkl"[d]; return "for (let %s = 0; %s < %d; %s++) { %s %s }"%(v,v,r.randrange(1,6),v,st(d+1),st(d+1))
        if k==8 and d<2: return "try { %s if (%s) throw %s; %s } catch (e) { %s = typeof e === 'object' ? 1 : e; }"%(st(d+1),ex(2),ex(2),st(d+1),r.choice(names))
        if k==9 and d<2: return "switch (%s) { case 1: %s case %s: %s break; default: %s }"%(ex(),st(d+1),lit(),st(d+1),st(d+1))
        if k==10: return "{ const q = %s; fs.push(() => q); if (fs.length > 5) fs.shift(); %s = fs[0](); }"%(ex(2),r.choice(names))
        if k==11: return "if (%s) %s;"%(ex(2),r.choice(["continue","break"]) )
        if k==12: return "for (const q of [%s,%s]) %s = q;"%(ex(2),ex(2),r.choice(names))
        if k==13: return "outer = %s; %s = outer;"%(ex(2),r.choice(names))
        if k==14: return "arr.length = %s;"%r.choice(["8","arr.length","i&7"])
        return "[%s,%s] = [%s,%s];"%(names[0],names[1],ex(2),ex(2))
    body=" ".join(st() for _ in range(r.randrange(1,7)))
    kind=r.choice(["function","function","function*"])
    y="if (i % 5 == 0) yield a;" if kind=="function*" else ""
    init=",".join("%s=%s"%(n,lit()) for n in names)
    call="[...f(%s,%s)]"%(lit(),lit()) if y else "f(%s,%s)"%(lit(),lit())
    return """%slet outer = 1;
const S = (v, d=0) => { try { return typeof v === 'bigint' ? v+'n' : Object.is(v,-0) ? '-0' : typeof v === 'object' && v && d < 3 ? (Array.isArray(v) || ArrayBuffer.isView(v) ? '['+Array.from(v, x => S(x,d+1))+']' : '{'+Object.keys(v).map(k=>k+':'+S(v[k],d+1))+'}') : typeof v === 'string' ? JSON.stringify(v.length > 200 ? v.length : v) : typeof v === 'function' ? 'f' : String(v); } catch (e) { return 'E'+e.name; } };
function g(x) { return x == null ? 0 : x; }
function h(x, y) { let s = x; for (let i = 0; i < 3; i++) { s = s + y; if (typeof s === 'string' && s.length > 99) return 1; } return s; }
%s f(p, p2) { let %s; const o = {x:1,y:2.5,z:'s',w:p}, arr = [1,2,3,4.5,p,6,7,8], fs = [], u8 = new Uint8Array(16), i16 = new Int16Array(16), f64 = new Float64Array(16), f32 = new Float32Array(16), i32 = new Int32Array(16), u32 = new Uint32Array(16), c8 = new Uint8ClampedArray(16), cl = x => { b = x; return a; };
 for (let i = 0; i < %d; i++) { %s for (const n of [a,b,c,d]) if (typeof n === 'string' && n.length > 300 || typeof n === 'bigint') { a = b = c = d = 1; } %s }
 return [a,b,c,d,o,arr,u8,i16,f64,f32,i32,u32,c8,p,p2,outer]; }
for (let k = 0; k < 4; k++) { try { console.log(S(%s)); } catch (e) { console.log('T', e && e.name ? e.name + ': ' + e.message : S(e), e && e.stack ? e.stack.split('\\n').filter(l => l.includes('script.js')).map(l => l.trim()).join('|') : ''); } }
"""%("'use strict'; " if r.random()<.5 else "",kind,init,r.choice([4,20,90]),body,y,call)
bad = slow = 0
for seed in range(seed0, seed0 + count):
    source, path = make(random.Random(seed)), os.path.join(folder, f"script-{seed0}.js")
    with open(path, "w") as file:
        file.write(source)
    said = []
    for program, seconds in (("plain", 20), ("jit", 90)):
        try:
            result = subprocess.run([os.path.join(folder, program), path], capture_output=True, timeout=seconds)
            said.append((result.returncode, result.stdout))
        except subprocess.TimeoutExpired:
            said.append(None)
            break
    if said[0] is None:
        slow += 1
    elif len(said) < 2 or said[0] != said[1]:
        bad += 1
        with open(os.path.join(folder, f"wrong-{seed}.js"), "w") as file:
            file.write(source)
        print(f"different: {folder}/wrong-{seed}.js", flush=True)
print(f"{count} programs from {seed0} on: {bad} different" + (f", {slow} too slow to compare" if slow else ""), flush=True)
sys.exit(bad > 0)
