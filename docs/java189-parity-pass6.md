# Java 1.8.9 parity, pass 6

Fixes from live testing on Hypixel.

## Chat
- Text in Java sessions is measured with the 1.8.9 `FontRenderer.getCharWidth` table, generated
  from the 1.8.9 jar (`ascii.png` widths and `glyph_sizes.bin`, `text/JavaFont189.hpp`). Server
  messages centred with spaces and the bold `▬` separator lines (64 × 5 = 320 px) now line up and
  wrap like vanilla. Bold adds 1 only to characters with a width.
- Wrapping follows `GuiUtilRenderComponents.splitText` (trimSpace false): the space starts the
  next line, and Perlin's "keep [brackets] together" rule is off for Java.
- Click events: `run_command` sends any value as a chat message (100 characters, as C01 keeps),
  `suggest_command` fills the chat input, and the chat stays open after a click like `GuiChat`.
  Links were hidden behind other UI layers in the hit test; that is fixed.

## Nametags (`RendererLivingEntity` / `RenderLiving` / `RenderArmorStand` / `Render`)
- Players: a team's visibility decides alone (`always` shows even an invisible player); without a
  team the player must be visible and carry no passenger. NPCs that servers hide with a rider are
  hidden.
- Armour stands: shown only with "always show", invisible or not.
- Other living entities: visible, no passenger, and always-shown or pointed at. Invisible ones
  never show a tag – this removes the label of the invisible wither servers keep in front of the
  player, which followed the crosshair.
- Other entities: always-shown custom names only.
- 1.8 boss bars: that wither (or an ender dragon) now drives the boss bar at the top, like
  `BossStatus`.

## Rendering
- Sword blocking (EnumAction.BLOCK) uses `ItemRenderer.doBlockTransformations`, without the swing.
  Java held items use the classic first-person path.
- Beds in hand are the flat item sprite, as in 1.8.9.
- Wall torches map Java facing to Bedrock `torch_facing_direction` correctly (Bedrock names the side
  the torch hangs on).
- End portals draw only their top surface at 0.75, fully lit, like `TileEntityEndPortalRenderer`
  (without its animated parallax layers).

## Movement
- Chunks the server has not sent collide as air (vanilla `EmptyChunk`) instead of Bedrock's solid
  stand-in, which pushed the player back at chunk edges.
- The sprint speed is computed like the attribute (modifier 0.30000001192092896 in double, read as
  float).
- Block shapes are cached for each physics tick (fewer level locks while moving near blocks).
- `moveEntity` (sneak edge probes, step paths, collision order), friction, jumping and sprint
  stopping were re-checked against 1.8.9 and match.

## Skins and capes (Java accounts)
- Done in the wardrobe uploads the chosen skin to the Minecraft profile (or resets it to the
  default) when it changed; servers show it from the next join.
- The account's own Mojang capes are listed as "(Java)" cards; picking one activates it, "No Cape"
  hides it. Custom capes still only show for others on Bedrock (shown in the cape heading).
