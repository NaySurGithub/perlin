#!/usr/bin/env python3
"""Extract numeric per-biome tint references (no Minecraft textures or code shipped)."""
import argparse, io, json, struct, zipfile
from pathlib import Path
from PIL import Image

p=argparse.ArgumentParser();p.add_argument('jar',type=Path);p.add_argument('output',type=Path);a=p.parse_args()
def f32(x): return struct.unpack('f',struct.pack('f',x))[0]
def clamp(x): return max(0.,min(1.,f32(x)))
with zipfile.ZipFile(a.jar) as jar:
    maps={k: Image.open(io.BytesIO(jar.read(f'assets/minecraft/textures/colormap/{k}.png'))).convert('RGB') for k in ('foliage','dry_foliage')}
    rows=[]
    for path in sorted(jar.namelist()):
        if not path.startswith('data/minecraft/worldgen/biome/') or not path.endswith('.json'): continue
        name=Path(path).stem;d=json.loads(jar.read(path));t=clamp(d['temperature']);r=clamp(d['downfall']);effects=d.get('effects',{})
        x=int((1.-t)*255.);y=int((1.-r*t)*255.)
        rgb=[]; explicit=[]
        for kind in maps:
            v=effects.get(kind+'_color');explicit.append(v is not None)
            if isinstance(v,str): val=int(v.lstrip('#'),16)
            elif isinstance(v,int): val=v&0xffffff
            else:
                R,G,B=maps[kind].getpixel((x,y));val=(R<<16)|(G<<8)|B
            rgb.append(val)
        rows.append(f'    {{"{name}", 0x{rgb[0]:06x}, 0x{rgb[1]:06x}, {t:.9f}f, {r:.9f}f, {str(explicit[0]).lower()}, {str(explicit[1]).lower()}}},')
a.output.write_text('// Generated numeric reference from Java 26.3 biome definitions and colormap samples.\n'+'\n'.join(rows)+'\n')
print(len(rows),'biome color records')
