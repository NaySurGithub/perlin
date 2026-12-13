"""Model the exact output bounds of the EASU and terminal-mip shortcuts."""
from pathlib import Path
import math
import random
rng = random.Random(14921)
root = Path(__file__).resolve().parents[1] / "src/shaders/slang"
src = (root / "programs/upscale.slang").read_text()
assert src.index("if (all(f0 == g)") < src.index("vec3 b = fetchPx(base")
reads = 0
for i in range(50000):
    central = [[rng.random() for _ in range(3)] for _ in range(4)]
    if i % 3 == 0:
        central = [central[0]] * 4
    # Arbitrary finite filter output, including overshoot. The clamp is the final operation.
    filtered = [rng.uniform(-4, 4) for _ in range(3)]
    reference = [max(min(x[c] for x in central), min(max(x[c] for x in central), filtered[c])) for c in range(3)]
    equal = all(x == central[0] for x in central)
    result = central[0] if equal else reference
    assert result == reference
    reads += 4 if equal else 12
print(f"50000 EASU clamp cases: {50000*12} -> {reads} modeled texture reads")
for f in ["rd_block_sampling.slang", "vv_block_sampling.slang"]:
    assert '#include "block_sampling.slang"' in (root / f).read_text()
    shader = (root / "block_sampling.slang").read_text()
    assert "u_textureInfo.z > 0.0 && lod >= u_textureInfo.z - 1.0" in shader
    for _ in range(25000):
        size = 2 ** rng.randint(0, 10)
        max_mip = int(math.log2(size))
        lod = rng.uniform(max_mip, max_mip + 4)
        chosen = min(int(lod), max_mip)
        dim = size >> chosen
        assert dim == 1
        for _ in range(2):
            uv = rng.uniform(-1024, 1024)
            adjusted = uv + rng.uniform(-1, 1) / size
            assert math.floor(uv * dim) % dim == math.floor(adjusted * dim) % dim == 0
print("50000 terminal-mip repeat-address comparisons passed")

# Model the broadened RGSS same-texel shortcut at both mip levels.
checks = 0
old_reads = new_reads = 0
for f in ["rd_block_sampling.slang", "vv_block_sampling.slang"]:
    assert '#include "block_sampling.slang"' in (root / f).read_text()
    shader = (root / "block_sampling.slang").read_text()
    assert "if (maxMip >= 0.0)" in shader
    taps = ((.125,.375),(-.125,-.375),(.375,-.125),(-.375,.125))
    for _ in range(50000):
        size = 2 ** rng.randint(2, 10)
        max_mip = int(math.log2(size))
        lod = rng.uniform(0,max_mip+2)
        uv = (rng.uniform(-32,32),rng.uniform(-32,32))
        mip_size = max(1, size >> int(lod))
        phases = [(u*mip_size)%1 for u in uv]
        guard = .375*mip_size/size+.0078125
        skip = lod >= max_mip or (max(map(abs,uv))*mip_size <= 8192 and all(guard < x < 1-guard for x in phases))
        old_reads += 4
        new_reads += 1 if skip else 4
        if skip:
            for d in (mip_size, max(1,mip_size//2)):
                center = tuple(math.floor(u*d)%d for u in uv)
                for tap in taps:
                    assert tuple(math.floor((u+t/size)*d)%d for u,t in zip(uv,tap)) == center
            checks += 1
print(f"100000 RGSS mip-zero through terminal cases: {checks} collapsed; {old_reads} -> {new_reads} modeled taps")
