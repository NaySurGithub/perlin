"""Differential models of the new packed depth and grouped culling algorithms.
These compare the shader math, not native shader execution.
"""
import math
import random
import struct

rng = random.Random(8675309)

def reduce(src):
    h,w=len(src),len(src[0])
    return [[min(src[y][x],src[y][min(x+1,w-1)],src[min(y+1,h-1)][x],src[min(y+1,h-1)][min(x+1,w-1)]) for x in range(0,w,2)] for y in range(0,h,2)]

def encode(d):
    return struct.unpack('<I',struct.pack('<f',min(d,1.0)))[0]>>16 if d>0 else 0

def decode(n):
    return struct.unpack('<f',struct.pack('<I',n<<16))[0]

def pack(a,b): return a|(b<<16)
def unpack_min(a): return min(a&65535,a>>16)
def pairmin(a,b): return min(unpack_min(a),unpack_min(b))
def to_words(src):
    return [[pack(row[x],row[min(x+1,len(row)-1)]) for x in range(0,len(row),2)] for row in src]

def packed_batch(src,w,h,levels,from_depth):
    sizes=[(((w-1)>>l)+1,((h-1)>>l)+1) for l in range(1,levels+1)]
    out=[[[None]*((dw+1)//2) for _ in range(dh)] for dw,dh in sizes]
    dw,dh=sizes[0]
    def reduced(x,y):
        sx,sy=x*2,y*2
        y1=min(sy+1,h-1)
        if from_depth:
            x1=min(sx+1,w-1)
            return min(src[sy][sx],src[sy][x1],src[y1][sx],src[y1][x1])
        return pairmin(src[sy][sx//2],src[y1][sx//2])
    for gy in range(0,dh,8):
        for gx in range(0,(dw+1)//2,8):
            tile=[0]*64
            for ly in range(8):
                for lx in range(8):
                    px,py=gx+lx,gy+ly
                    x,y=min(px*2,dw-1),min(py,dh-1)
                    word=pack(reduced(x,y),reduced(min(x+1,dw-1),y))
                    tile[ly*8+lx]=word
                    if px<(dw+1)//2 and py<dh: out[0][py][px]=word
            for level in range(1,levels):
                stride=1<<(level-1)
                nw,nh=sizes[level]
                for ly in range(0,8,2*stride):
                    for lx in range(0,8,2*stride):
                        at=ly*8+lx
                        a=pairmin(tile[at],tile[at+8*stride])
                        b=pairmin(tile[at+stride],tile[at+9*stride])
                        x,y=(gx+lx)>>level,(gy+ly)>>level
                        if x*2+1>=nw:b=a
                        tile[at]=pack(a,b)
                        if x<(nw+1)//2 and y<nh:out[level][y][x]=tile[at]
    return out,sizes

sizes=[(1,1),(1,257),(257,1),(2,2),(3,5),(15,17),(16,16),(17,17),(63,65),(128,127)]+[(rng.randrange(1,96),rng.randrange(1,96)) for _ in range(1000)]
for w,h in sizes:
    raw=[[struct.unpack('<f',struct.pack('<f',rng.random()**5))[0] for _ in range(w)] for _ in range(h)]
    src=[[encode(d) for d in row] for row in raw]
    assert all(decode(x)<=d for row,rr in zip(src,raw) for x,d in zip(row,rr))
    want=[];ref=src
    while True:
        ref=reduce(ref);want.append(to_words(ref))
        if len(ref)==len(ref[0])==1:break
    got=[];packed=False
    while len(got)<len(want):
        out,dims=packed_batch(src,w,h,min(4,len(want)-len(got)),not packed)
        got.extend(out);src=out[-1];w,h=dims[-1];packed=True
    assert got==want,(w,h)
print(f'{len(sizes)} packed pyramids: exact min reduction in encoded space, conservative depth rounding')
for w,h in [(1920,1080),(2560,1440),(3840,2160)]:
    full=packed=0
    while True:
        w,h=(w+1)//2,(h+1)//2
        full+=w*h*4;packed+=(w+1)//2*h*4
        if w==h==1:break
    print(f'pyramid allocation {full} -> {packed} bytes')

# Randomized chunk bounds and section planes: classify whole chunks and
# preserve partial intersections. Count logical record loads, not GPU cycles.
def classify(lo,hi,planes,conservative=False):
    full=True
    for p in planes:
        top=sum(p[i]*(hi[i] if p[i]>=0 else lo[i]) for i in range(3))+p[3]
        margin=1e-6*(sum(abs(p[i]*(hi[i] if p[i]>=0 else lo[i])) for i in range(3))+abs(p[3])+1) if conservative else 0
        if top < -margin:return 0
        bottom=sum(p[i]*(lo[i] if p[i]>=0 else hi[i]) for i in range(3))+p[3]
        margin=1e-6*(sum(abs(p[i]*(lo[i] if p[i]>=0 else hi[i])) for i in range(3))+abs(p[3])+1) if conservative else 0
        full=full and bottom>=margin
    return 2 if full else 1

sections=loads=0
for _ in range(30000):
    planes=[tuple(rng.uniform(-1,1) for _ in range(3))+(rng.uniform(-100,100),) for _ in range(6)]
    x,z=rng.randrange(-80,80),rng.randrange(-80,80)
    bounds=[((x,y,z),(x+16,y+16,z+16)) for y in rng.sample(range(-64,160,16),rng.randrange(1,15))]
    lo=(x,min(a[1] for a,b in bounds),z);hi=(x+16,max(b[1] for a,b in bounds),z+16)
    cls=classify(lo,hi,planes,True)
    sections+=len(bounds);loads+=len(bounds) if cls else 0
    for a,b in bounds:
        ref=bool(classify(a,b,planes));got=bool(cls and (cls==2 or classify(a,b,planes)))
        assert got==ref
print(f'30000 chunk bounds: identical section frustum decisions; {sections} -> {loads} logical record loads in randomized model')

# Light rejection only removes a light that cannot improve the maximum.
roots=old_roots=0
for _ in range(30000):
    lights=[(rng.uniform(0,15),[rng.uniform(-30,30) for _ in range(3)]) for _ in range(rng.randrange(9))]
    old=max([0]+[level-math.sqrt(sum(d*d for d in delta)) for level,delta in lights]);old_roots+=len(lights)
    best=0
    for level,delta in lights:
        reach=level-best
        if reach<=0:continue
        d2=sum(d*d for d in delta)
        if d2<=(reach+0.0001)**2:
            roots+=1;best=max(best,level-math.sqrt(d2))
        if best>=15:best=15;break
    assert abs(best-min(old,15))<1e-10
print(f'30000 lighting cases: identical maximum; {old_roots} -> {roots} square roots in model')

# Fog and visibility fast paths preserve the old equation (including water)
# at endpoints. Simulate each RGB component independently.
for _ in range(20000):
    lit,haze,fogColor,hazeA,dist,range_= [rng.random() for _ in range(6)]
    f=rng.choice([0.,1.,rng.random()]);vis=rng.choice([0.,1.,rng.random()]);water=rng.choice([False,True])
    def fog_mix(color):
        c=color*(1-hazeA)+haze*hazeA
        if water:
            trans=math.exp(-dist/max(range_,.1));return c*trans+haze*(1-trans)
        return c*(1-f)+fogColor*f
    old=fog_mix(fogColor*(1-vis)+lit*vis)
    got=fogColor if f==1 and not water else fog_mix(fogColor) if vis==0 else old
    assert abs(old-got)<1e-12
print('20000 fog endpoint cases preserve RGB, including underwater fallback')
