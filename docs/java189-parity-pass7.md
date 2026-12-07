# Java 1.8.9 pass 7: build fix and hot-path work

## Build fix
- `InventoryScreen.cpp`: clang-cl read `"\xC2\xA7a"` as one hex escape (`\xA7a`) and failed with
  "hex escape sequence out of range". Every section-sign escape followed by a hex digit is now split
  into adjacent literals (`"\xC2\xA7" "a"`), which concatenate to the same bytes on every compiler.
- `JavaWindows.hpp`: the NBT tree no longer stores `std::pair<std::string, Nbt>` inside `Nbt`
  (an incomplete type that MSVC's and libstdc++'s debug checks reject); compound entries are now
  `NbtField { key, value }` and every member is defined after both types are complete.

## Performance
- Text wrapping (`WrapFormattedText.hpp`) measured the whole line again for every character, which
  was quadratic in line length and ran for every chat line, tooltip and book page whenever the
  font or width changed. It now keeps a running width (tracking bold through `§l`/`§r`), so a line
  costs one pass.
- Java glyph widths (`JavaFont189.hpp`): characters 0-255 come from a 256-byte table built once;
  only other code points fall back to the binary search over the width runs.
- Boss bars on Java servers searched for withers and dragons by copying every tracked entity each
  frame. `EntityTracker::Visit` reads them in place under the lock, so the per-frame copy and its
  allocations are gone.

## Conduit
Conduit's hot paths (pipeline and bind-group changes, descriptor flushing, draw recording, the
swapchain present path) already filter redundant state, use a single-set fast path and inline
scratch storage. No change was made there, since no measured gain was available without a profile
from the target machine.

## Verified
All Java 1.8.9 self-tests pass: wire 208, controller 96, inventory 87, screens 63, mining 24,
events 125, play 116, teams 906, protocol, world and parity (91,846 checks).

## Follow-up: macOS / Android builds
- `WardrobeController.cpp`: libc++ stores file times as `__int128`, so `std::to_string(stamp)` had no
  exact overload on macOS and Android. The stamp is now a `long long`, and the slim-arms flag is
  passed as an int.
- macOS launch crash ("Symbol not found: std::pmr::monotonic_buffer_resource"): the entity pass in
  `JavaPack.cpp` used `std::pmr`, which Apple's system libc++ only provides from macOS 14, while
  Perlin targets 12.0. It is replaced by a reused, sorted thread-local vector (no per-pass allocation
  once warm), and `<memory_resource>` is no longer included.

## Follow-up: Java boss bar
- On Java servers the boss bar was drawn twice: once by the Bedrock HUD (Bedrock text metrics) and
  once by the server layer (Java metrics). Plain names lined up, but bold names (Hypixel's sale
  banners) measured differently, so the two copies split into a garbled double image. Java now
  draws it only in the server layer, including when a pack overrides the HUD.
- The bar matches `GuiIngame.renderBossHealth`: the 182x5 pink sprites from 1.8.9 `icons.png`
  (background v=74, fill v=79, drawn pixel for pixel), filled to `(int)(health * 183)` at
  `(width/2 - 91, 12)`, and the name centred at y = 2 in white with a drop shadow, measured like
  `getStringWidth` (bold adds 1 per glyph).
