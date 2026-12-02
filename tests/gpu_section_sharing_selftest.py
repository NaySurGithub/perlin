"""CPU models for shared section visibility and magnification sampling.
These compare scheduling decisions and texel identity; they do not execute GPU code.
"""
import math
import random
import struct

rng = random.Random(8675309)
old_coarse = new_coarse = old_hiz = new_hiz = 0
for _ in range(50000):
    groups = []
    for _ in range(rng.randint(1, 24)):
        n = rng.randint(1, 3)
        coarse = bool(rng.getrandbits(1))
        seen = bool(rng.getrandbits(1))
        history = [rng.getrandbits(1) for _ in range(n)]
        groups.append((coarse, seen, history))
    old_early, old_late, old_history = [], [], []
    new_early, new_late, new_history = [], [], []
    # Each record used to repeat the section's spatial and depth tests.
    for coarse, seen, history in groups:
        for was in history:
            old_coarse += 1
            old_hiz += int(coarse)
            old_early.append(coarse and bool(was))
            old_late.append(coarse and seen and not was)
            old_history.append(coarse and seen)
    for coarse, seen, history in groups:
        new_coarse += 1
        new_hiz += int(coarse)
        for was in history:
            new_early.append(coarse and bool(was))
            new_late.append(coarse and seen and not was)
            new_history.append(coarse and seen)
    assert (old_early, old_late, old_history) == (new_early, new_late, new_history)
print(f'50000 multi-layer section sets: coarse tests {old_coarse} -> {new_coarse}; Hi-Z tests {old_hiz} -> {new_hiz}; all histories and draws match')

# Explicit float32 rounding, including negative coordinates and near-boundary
# inputs. For magnification, the original adjustment increases the distance
# from the same integer texel boundary. POT mip boundaries are nested.
f = lambda x: struct.unpack('f', struct.pack('f', x))[0]
eligible = 0
for _ in range(100000):
    tile = 1 << rng.randrange(1, 10)
    pixel = f(1 / tile)
    uv = [f(rng.uniform(-12000, 12000) / tile) for _ in range(2)]
    if rng.randrange(4) == 0:
        uv = [f((rng.randrange(-5000, 5000) + rng.choice([0, .0001, .9999, .5])) / tile) for _ in range(2)]
    ratio = [f(rng.random()) for _ in range(2)]
    # Model the actual shader's rounded squared screen footprint.
    screen2 = [f(f(q * pixel) ** 2) for q in ratio]
    texels = [f(q / pixel) for q in uv]
    phase = [f(q - math.floor(q)) for q in texels]
    guard = 1 / 128
    if max(abs(q) for q in texels) > 8192 or not all(guard < q < 1-guard for q in phase):
        continue
    old = []
    for q, s2 in zip(texels, screen2):
        center = f(math.floor(f(q + .5)) - .5)
        offset = f(q - center)
        offset = f(f(f(offset - .5) * pixel) / max(f(math.sqrt(s2)), f(1e-8)))
        offset = max(0., min(1., f(offset + .5)))
        old.append(f(f(center + offset) * pixel))
    for mip in range(int(math.log2(tile)) + 1):
        dim = tile >> mip
        for a,b in zip(uv,old):
            assert math.floor(f(a * dim)) % dim == math.floor(f(b * dim)) % dim, (a,b,dim)
    eligible += 1
assert eligible > 25000
print(f'100000 float32 magnification cases: {eligible} guarded fast-path cases matched every nested mip texel')

# Check the fixed rays denominator against float32 recurrence and the
# original division. A reciprocal multiply differs by normal FP rounding.
w, total = 1., 0.
for _ in range(16):
    total = f(total+w)
    w = f(w*f(1.06))
inv = f(0.03895216063)
assert inv == f(1/total)
for _ in range(10000):
    s = f(rng.random()*total)
    assert abs(f(s/total)-f(s*inv)) <= 2**-23
print('10000 sun-ray normalization cases: original recurrence preserved within float32 rounding')
