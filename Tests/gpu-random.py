# Random programs for X51/Tools/gpushaders.c, one to a line: python3 gpu-random.py SEED
import random,sys
seed=int(sys.argv[1]); random.seed(seed); L=random.Random(seed)
def f(d):
    if d<=0: return L.choice(['v.x','v.y','v.z','v.w','a','b','c','list[%d]'%L.randrange(5),'%.2f'%L.uniform(0,3),'p.x','q.w','textureLod(d, vec2(%s, %s), 0.0).x'%(L.choice(['a','v.x','q.z']),L.choice(['b','c','p.y'])),'texelFetch(f, ivec2(k & 63, m & 31), 0).%s'%L.choice('xyzw'),'1.0','0.5'])
    k=L.randrange(17); x=lambda:f(d-1)
    return ['(%s + %s)'%(x(),x()),'(%s - %s)'%(x(),x()),'(%s * %s)'%(x(),x()),'(%s * %s + %s)'%(x(),x(),x()),'min(%s, %s)'%(x(),x()),'max(%s, %s)'%(x(),x()),'abs(%s)'%x(),'-(%s)'%x(),
      'clamp(%s, -2.0, 2.0)'%x(),'mix(%s, %s, 0.25)'%(x(),x()),'(%s ? %s : %s)'%(t(d-1),x(),x()),'(%s / (abs(%s) + 1.0))'%(x(),x()),'float(%s)'%i(d-1),'sqrt(abs(%s) + 0.01)'%x(),'dot(vec2(%s, %s), vec2(%s, 0.5))'%(x(),x(),x()),'step(9.0, %s)'%x(),'exp2(clamp(%s, -3.0, 3.0))'%x()][k]
def i(d):
    if d<=0: return L.choice(['k','m','int(v.x * 9.0)','int(v.z * 5.0)',str(L.randrange(0,40)),'3','1'])
    x=lambda:i(d-1); k=L.randrange(13)
    return ['(%s + %s)'%(x(),x()),'(%s - %s)'%(x(),x()),'((%s & 255) * (%s & 255))'%(x(),x()),'(%s & %s)'%(x(),x()),'(%s | %s)'%(x(),x()),'(%s ^ %s)'%(x(),x()),'(%s >> %d)'%(x(),L.randrange(6)),'((%s & 1023) << %d)'%(x(),L.randrange(6)),
      'min(%s, %s)'%(x(),x()),'max(%s, %s)'%(x(),x()),'(%s / %d)'%(x(),L.choice([1,3,7,-5])),'(%s %% %d)'%(x(),L.choice([2,3,17])),'(%s ? %s : %s)'%(t(d-1),x(),x())][k]
def t(d):
    k=L.randrange(6)
    if k<4 or d<=0:
        # not near to equal: the last bit may differ
        return '%s %s %s'%(i(max(d,0)),L.choice(['<','<=','==','!=','>','>=']),i(max(d-1,0)))
    return '(%s %s %s)'%(t(d-1),L.choice(['&&','||','^^']),t(d-1))
def s(d):
    k=L.randrange(8)
    if k<4 or d<=0:
        if L.random()<.7: return '%s = %s;'%(L.choice('abc'),'clamp(%s, -50.0, 50.0)'%f(2))
        return '%s = %s & 4095;'%(L.choice('km'),i(2))
    if k<6: return 'if (%s) { %s } else { %s }'%(t(2),s(d-1)+s(d-1),s(d-1))
    if k==6: return 'for (int n%d = 0; n%d < (k & 7); n%d++) { %s if (%s) break; }'%(d,d,d,s(d-1),t(1))
    return 'for (int n%d = 0; n%d < %d; n%d++) { if (%s) continue; %s }'%(d,d,L.randrange(1,5),d,t(1),s(d-1))
for n in range(49):
    print('uniform highp sampler2D d; uniform highp sampler2D f; void main() { vec4 p = v.wzyx * 0.5, q = v * v.yxwz; float a = v.x, b = v.y * 2.0, c = v.z; int k = int(v.w * 6.0) + 7, m = int(v.y * 4.0); '+' '.join(s(2) for _ in range(L.randrange(2,5)))+' o = vec4(a + p.z + q.x, b + p.w + q.y, c + p.x + p.y, float(k * 3 + m) + q.z + q.w); }')
