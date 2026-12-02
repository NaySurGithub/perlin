#!/usr/bin/env python3
"""Reference math tests for fractional bloom and packed-depth word tests."""
import math
import random
import struct
from pathlib import Path
import sys
sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
from renderdragon_to_slang import convert

rng = random.Random(20261202)

def pair(center, a):
    base = math.floor(center)
    f = center-base
    left, right = f-a, f+a
    w0 = max(-left, 0)
    w1 = 2*(1-f)+1-abs(left)+max(1-right, 0)
    w2 = 2*f+max(left, 0)+1-abs(right-1)
    w3 = max(right-1, 0)
    assert min(w0,w1,w2,w3)>=-1e-12
    wa,wb=w0+w1,w2+w3
    assert abs(wa+wb-4)<1e-12
    # Coordinates in texel-center space (normalized shader coordinate minus .5).
    return ((base-1+w1/max(wa,1e-8),wa),(base+1+w3/max(wb,1e-8),wb))

def sample(img,x,y):
    w,h=len(img[0]),len(img)
    ix,iy=math.floor(x),math.floor(y)
    fx,fy=x-ix,y-iy
    def tex(a,b):return img[max(0,min(h-1,b))][max(0,min(w-1,a))]
    return (tex(ix,iy)*(1-fx)+tex(ix+1,iy)*fx)*(1-fy)+(tex(ix,iy+1)*(1-fx)+tex(ix+1,iy+1)*fx)*fy

worst=0
for i in range(20000):
    w,h=rng.randint(2,12),rng.randint(2,12)
    ow,oh=2*w+rng.randrange(2),2*h+rng.randrange(2)
    scale=rng.uniform(0.1,min(ow/w,oh/h))
    ax,ay=scale*w/ow,scale*h/oh
    x,y=(rng.randrange(ow)+.5)*w/ow-.5,(rng.randrange(oh)+.5)*h/oh-.5
    img=[[rng.random()*16 for _ in range(w)] for _ in range(h)]
    ref=sum(sample(img,x+dx*ax,y+dy*ay)*wx*wy for dx,wx in [(-1,1),(0,2),(1,1)] for dy,wy in [(-1,1),(0,2),(1,1)])/16
    opt=sum(sample(img,xx,yy)*wx*wy for xx,wx in pair(x,ax) for yy,wy in pair(y,ay))/16
    worst=max(worst,abs(ref-opt))
    assert abs(ref-opt)<1e-10
print('20000 fractional bloom cases; max double precision error',worst)

def encode(d):return struct.unpack('<I',struct.pack('<f',d))[0]>>16

def decode(d):return struct.unpack('<f',struct.pack('<I',d<<16))[0]
oldloads=newloads=0
for i in range(50000):
    w,h=rng.randrange(1,32),rng.randrange(1,16)
    rows=[[encode(rng.random()) for _ in range(w)] for _ in range(h)]
    packed=[[row[x] | ((row[x+1] if x+1<w else 0)<<16) for x in range(0,w,2)] for row in rows]
    x0=rng.randrange(w); x1=rng.randrange(x0,w)
    y0=rng.randrange(h); y1=rng.randrange(y0,h)
    nearest=rng.choice([rng.random(),0,decode(rows[y0][x0]),float('nan')])
    def ref():
        global oldloads
        for y in range(y0,y1+1):
            for x in range(x0,x1+1):
                oldloads+=1
                if not nearest<decode(rows[y][x]):return False
        return True
    def opt():
        global newloads
        for y in range(y0,y1+1):
            x=x0
            while x<=x1:
                word=packed[y][x//2];newloads+=1
                if not x%2 and x<x1:
                    d=min(word&65535,word>>16);x+=2
                else:
                    d=(word>>(16*(x%2)))&65535;x+=1
                if not nearest<decode(d):return False
        return True
    assert ref()==opt()
assert newloads<=oldloads
print('50000 packed depth comparisons:',oldloads,'->',newloads,'logical word loads')
vs='$input a_position\n$output v_layer, v_uv\nvoid main() { gl_Position = vec4(a_position, 1.0); v_layer = 3.0; v_uv = vec2(0.0, 0.0); }'
fs='$input v_layer, v_uv\nvoid main() { gl_FragColor = vec4(v_uv, v_layer, 1.0); }'
varying='vec3 a_position : POSITION;\nfloat v_layer : TEXCOORD0;\nvec2 v_uv : TEXCOORD1;\n'
converted=convert(vs,fs,varying,[],inline=False,flat_varyings=('v_layer',))
assert converted.count('nointerpolation float v_layer')==2
assert 'nointerpolation vec2 v_uv' not in converted
print('flat terrain shader interface generation passed')
