"""Differential CPU models of grouped visibility and shader early-outs.
This does not execute native shader binaries or measure GPU performance.
"""
import math
import random
rng=random.Random(72317)

def check(p,lo,hi,far):
    q=[hi[i] if (p[i]>=0)==far else lo[i] for i in range(3)]
    return sum(p[i]*q[i] for i in range(3))+p[3]

old_planes=new_planes=old_shadow_records=new_shadow_records=0
old_cave_reads=new_cave_reads=0
for t in range(50000):
    x,z=rng.randrange(-1000000,1000000),rng.randrange(-1000000,1000000)
    ys=rng.sample(range(-64,320,16),rng.randrange(1,25))
    sections=[((x,y,z),(x+16,y+16,z+16)) for y in ys]
    lo=(x,min(ys),z);hi=(x+16,max(ys)+16,z+16)
    # Planes near the parent so some cases are fully inside, some intersect,
    # and some outside. Plane equations include large coordinate cancellation.
    planes=[]
    for _ in range(6):
        p=tuple(rng.uniform(-1,1) for _ in range(3));
        planes.append(p+(-sum(p[i]*lo[i] for i in range(3))+rng.uniform(-100,350),))
    outside=False;mask=[]
    for j,p in enumerate(planes):
        margin=1e-6*(sum(abs(p[i])*max(abs(lo[i]),abs(hi[i])) for i in range(3))+abs(p[3])+1)
        if check(p,lo,hi,True)<-margin:outside=True;break
        if not check(p,lo,hi,False)>=margin:mask.append(j)
    # Model the previous grouped camera path (all 6 planes for partial
    # chunks), and new subset; compare with per-section reference as well.
    for a,b in sections:
        ref=all(check(p,a,b,True)>=0 for p in planes)
        prev=not outside
        if prev and mask:
            for p in planes:
                old_planes+=1
                if check(p,a,b,True)<0:prev=False;break
        got=not outside
        if got:
            for j in mask:
                new_planes+=1
                if check(planes[j],a,b,True)<0:got=False;break
        assert prev==got==ref
    # Shadow pass previously loaded every record in the slice.
    start=rng.randrange(len(sections));end=rng.randrange(start+1,len(sections)+1)
    old_shadow_records+=end-start
    new_shadow_records+=0 if outside else end-start
    # One cave-mask fetch per parent instead of each valid section.
    cave=rng.getrandbits(32);use_cave=bool(rng.getrandbits(1));valid_slot=bool(rng.getrandbits(1))
    cached=cave if use_cave and valid_slot else 0xffffffff
    if not outside:
        new_cave_reads+=int(use_cave and valid_slot)
        for _ in sections:
            bit=rng.choice([255,rng.randrange(32)])
            old_cave_reads+=int(use_cave and valid_slot and bit<32)
            old=not (use_cave and valid_slot and bit<32) or bool(cave&(1<<bit))
            new=bit>=32 or bool(cached&(1<<(bit&31)))
            assert old==new
assert new_planes<old_planes
print(f'50000 hierarchical camera/shadow cases: identical visibility, partial-child plane tests {old_planes} -> {new_planes}; shadow record reads {old_shadow_records} -> {new_shadow_records}; cave reads {old_cave_reads} -> {new_cave_reads} (modeled)')

def clamp(x,a=0.,b=1.):return min(b,max(a,x))
def mix(a,b,t):return a+(b-a)*t
def smooth(a,b,x):t=clamp((x-a)/(b-a));return t*t*(3-2*t)
def luma(v):return sum(a*b for a,b in zip(v,(.2126,.7152,.0722)))
def aces(x):return clamp(x*(2.51*x+.03)/(x*(2.43*x+.59)+.14))
def hable(x):return ((x*(.15*x+.05)+.004)/(x*(.15*x+.5)+.06))-.0667
skipped=0
for _ in range(30000):
    x=[rng.random()**3*8 for _ in range(3)];mode=rng.randrange(3);l=luma(x);a=aces(l);blend=clamp((a-.6)/.4)
    hue=[v*a/max(l,1e-5) for v in x]
    curves=[[clamp(mix(h,aces(v),blend)) for h,v in zip(hue,x)], [clamp(hable(v*2.2)/.725) for v in x],[clamp(v*(1+l/4)/(1+l)*1.25) for v in x]]
    if mode==0:
        if blend==0:got=[clamp(h) for h in hue];skipped+=1
        else:got=[clamp(mix(h,aces(v),blend)) for h,v in zip(hue,x)]
    elif mode==1:got=[clamp(hable(v*2.2)/.725) for v in x]
    else:got=[clamp(v*(1+l/4)/(1+l)*1.25) for v in x]
    assert all(abs(a-b)<1e-12 for a,b in zip(curves[mode],got))
print(f'30000 tone-map cases: identical selected output; {skipped} luminance-only ACES cases')

cloud_skip=bloom_skip=held_skip=0
for _ in range(30000):
    sky,cloud,shadows=[rng.choice([0,1]) for _ in range(3)];strength=rng.choice([0,rng.random()]);y,mid,ly=rng.uniform(-100,400),rng.uniform(0,300),rng.uniform(-1,1);c=rng.random()
    old=max(1-.3*c*smooth(.05,.25,ly)*sky*cloud*shadows*(y<=mid)*strength,.2)
    skip=not sky or not cloud or not shadows or not strength or y>mid or ly<=.05
    got=1 if skip else max(1-.3*c*smooth(.05,.25,ly)*strength,.2);cloud_skip+=skip
    assert abs(old-got)<1e-12
    br=rng.random();threshold=rng.uniform(.7,.82);knee=.18;delta=br-threshold
    old=max(clamp(delta+knee,0,2*knee)**2/(4*knee),delta)/max(br,1e-4)
    skip=delta+knee<=0 and delta<=0;bloom_skip+=skip
    got=0 if skip else max(clamp(delta+knee,0,2*knee)**2/(4*knee),delta)/max(br,1e-4)
    assert old==got
    rel=[rng.uniform(-30,30) for _ in range(3)];d2=sum(v*v for v in rel);dist=math.sqrt(d2);held=rng.random();reach=3+held*11;bl=rng.random();dot=rng.uniform(-1,1)
    old=max(bl,clamp(1-dist/reach)**2*held*(.35+.65*max(dot,0)))
    skip=d2>=reach*reach;held_skip+=skip
    got=bl if skip else max(bl,clamp(1-dist/reach)**2*held*(.35+.65*max(dot,0)))
    assert old==got
    taps=20;old_t=1 if dist>96 else min(taps,6) if dist>48 else taps
    new_t=1 if d2>96*96 else min(taps,6) if d2>48*48 else taps;assert old_t==new_t
print(f'30000 cloud, bloom, held-light and shadow-distance cases each: matching outputs; zero-work cases {cloud_skip}, {bloom_skip}, {held_skip}')

for _ in range(30000):
    color=[rng.uniform(-.5,1.5) for _ in range(3)];saturation=rng.choice([1,rng.random()*2]);gamma=rng.choice([1,rng.uniform(.3,3)]);alpha=rng.choice([0,rng.random()]);tint=[rng.random() for _ in range(3)];vig=rng.choice([0,rng.random()]);radius=rng.random()*1.5;start=.5;inv=rng.choice([0,rng.random()]);gray=luma(color)
    old=[max(0,mix(gray,v,saturation))**(1/gamma) for v in color];old=[mix(v,t,alpha)*(1-vig*smooth(start,1.5,radius)) for v,t in zip(old,tint)];old=[mix(v,1-v,inv) for v in old]
    got=color if saturation==1 else [mix(gray,v,saturation) for v in color];got=[max(0,v) for v in got]
    if gamma!=1:got=[v**(1/gamma) for v in got]
    if alpha:got=[mix(v,t,alpha) for v,t in zip(got,tint)]
    if vig:got=[v*(1-vig*smooth(start,1.5,radius)) for v in got]
    if inv:got=[mix(v,1-v,inv) for v in got]
    assert all(abs(a-b)<1e-12 for a,b in zip(old,got))
print('30000 post-color comparisons: inactive effects skipped with matching output')
