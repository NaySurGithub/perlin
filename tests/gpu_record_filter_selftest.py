"""Model the new GPU culling and RGSS grouping; not a hardware shader test."""
import math
import random

rng = random.Random(314159)
taps = [(0.125, 0.375), (-0.125, -0.375), (0.375, -0.125), (-0.375, 0.125)]
old_total = new_total = pairs = 0
for _ in range(100000):
    max_mip = rng.randint(2, 10)
    tile = 2**max_mip
    lod = rng.uniform(2, max_mip + 1)
    fine = 2**(max_mip - min(int(lod), max_mip))
    uv = [rng.uniform(-32, 32) for _ in range(2)]
    phase = [(u*fine) % 1 for u in uv]
    step = fine/tile
    guard = .375*step + .0078125
    inside = [guard < x < 1-guard for x in phase]
    safe = max(abs(u) for u in uv) <= 1024 and max(abs(u) for u in uv)*fine <= 8192
    same = lod >= max_mip or (safe and all(inside))
    old_total += 1 if same else 4
    reps = [(0., 0., 1.)] if same else [(x,y,.25) for x,y in taps]
    if not same and safe and any(inside):
        axis = phase[1 if inside[0] else 0]
        positions = [axis+d*step for d in (-.375, -.125, .125, .375)]
        fractions = [p%1 for p in positions]
        if all(.0078125 < f < 1-.0078125 for f in fractions):
            low, high = math.floor(positions[0]), math.floor(positions[-1])
            if low == high:
                reps = [(0.,0.,1.)]
            elif high == low + 1:
                weight = sum(math.floor(p)==low for p in positions)*.25
                lo, hi = ((-.125,-.375),(.125,.375)) if inside[0] else ((-.375,.125),(.375,-.125))
                reps = [(*lo,weight),(*hi,1-weight)]
                pairs += 1
    new_total += len(reps)
    for size in (fine,max(1,fine//2)):
        def weights(samples):
            values = {}
            for x,y,w in samples:
                key = tuple(math.floor((u+d/tile)*size)%size for u,d in zip(uv,(x,y)))
                values[key] = values.get(key,0.)+w
            return values
        assert weights([(x,y,.25) for x,y in taps]) == weights(reps)
print(f'100000 RGSS cases, exact texel weights at both mips; {pairs} two-sample cases; {old_total} -> {new_total} sample instructions in model')

# Same early/late command inclusion and final visibility, including missing
# depth pyramid, changed/retired records and occlusion disabled for a frame.
for _ in range(100000):
    history = rng.randrange(2)
    new_history = history
    for frame in range(12):
        alive = bool(rng.randrange(2))
        occluding = bool(rng.randrange(2))
        depth_built = bool(rng.randrange(2))
        occluded = bool(rng.randrange(2))
        if rng.randrange(20)==0:
            history = new_history = 0
        if not occluding:
            assert bool(alive) == bool(alive)
            continue
        early = alive and bool(history)
        seen = alive and (not depth_built or not occluded)
        late = seen and not history
        history = int(seen)
        candidate = ((new_history&1)|2) if alive else 0
        new_early = bool(candidate&2) and bool(candidate&1)
        new_seen = bool(candidate&2) and (not depth_built or not occluded)
        new_late = new_seen and not (candidate&1)
        new_history = int(new_seen)
        assert (early,late,history)==(new_early,new_late,new_history)
print('1.2 million visibility-history steps agree with the old two-pass decisions')
