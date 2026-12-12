# Java 1.8.9 / 1.12.2 / 1.20.1 parity audit

Checked against the reference client JARs (bytecode via `javap`; no decompiled code is
included). Items marked **fixed** changed in this pass; **verified** means Perlin already
matched the reference.

## Network behaviour (anticheat-visible)

| Area | 1.8.9 | 1.12.2 | 1.20.1 |
| --- | --- | --- | --- |
| Movement packet choice, 9.0E-4 / 4.0E-8 thresholds, 20-tick refresh | verified | verified (counter before test, ground-only on change) | verified |
| Sprint then sneak entity actions before movement | verified | verified | verified |
| Sprint update while steering a vehicle | n/a (not sent) | n/a (not sent) | **fixed**: sent after the vehicle move |
| Swing / attack order | swing first, verified | attack first, verified | attack first, verified |
| Attack clicks discarded while using an item | verified | verified | verified |
| Cooldown reset on attack only outside spectator | n/a | **fixed** | **fixed** |
| Entity hitbox margin when aiming | 0.1, verified | **fixed**: 0.0 (was 0.1, extra reach) | **fixed**: 0.0 |
| Fireball-type projectiles hitbox margin 1.0 | **fixed** | **fixed** | **fixed** |
| Block / entity reach (4.5/3, creative 5/6) | verified | verified | verified |

## Combat and presentation

- Third-person arm poses per model (1.8.9 and 1.12.2 ModelBiped, 1.20.1 HumanoidModel):
  sword block pose, active-hand-only shield and bow, single posed arm while using an item in 1.20.1 (**fixed**).
- First-person hand dips after a hit and rises with the cooldown (strength cubed) in
  1.12.2 and 1.20.1 (**fixed**).
- Attack indicator uses the real Mojang sprites (**fixed**). The Attack Indicator video
  option offers Off / Crosshair / Hotbar like vanilla; the hotbar indicator is 18x18 at
  hotbar right + 6 (left - 22 when left-handed), fills from the bottom with
  `(int)(strength * 19)` rows and shows in every perspective (**fixed**).
- Client-side crit, sharpness and sweep prediction for 1.12.2; crit particles for 1.8.9 (**fixed**).
- Item tooltips per version (**fixed**).

## 1.20.1 world

Block names that differ from Bedrock, plus property decoding for logs, chains, walls,
buttons, torches, signs, glazed terracotta, pumpkins, repeaters, comparators, barrels,
lanterns, campfires, candles, sea pickles, amethyst, furnaces, smokers, blast furnaces,
dispensers, droppers, chests, ender chests, hoppers, ladders, levers, tripwire hooks,
cocoa, lecterns, beehives, looms, composters, respawn anchors, grindstones, bells,
dripstone, turtle eggs, bamboo, scaffolding, pink petals, propagules and dripleaves
(**fixed**). Beds, flower pots, wall heads and banners now map to their Bedrock blocks;
bed and banner colours come from block entity data that the Java path does not supply
yet. End rods, lightning rods and observers still use the older fallback because their
Bedrock facing convention is unverified.

## 1.12.2 world

All 4,080 numeric states were checked against the Bedrock palette. End stone bricks and
light gray glazed terracotta resolved to stone (**fixed**).

## Not yet audited

Pistons and vehicles beyond the existing fixtures, inventory click edge cases, block
placement prediction for every block, mob metadata.
