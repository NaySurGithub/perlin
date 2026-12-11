# Bedrock animation checks for 26.70

Java-style animations remain the default. Video → Bedrock Animations selects the pack path across sessions. A plugin can select the style independently for each perspective.

## What the reference establishes

These observations come from a read-only inspection of the 26.70 Windows client's query registrations, evaluators and controller schema. The tests use original synthetic clips.

- The deprecated first-person query returns zero. The first-person variable and context still identify the view.
- Walk distance counts grounded movement outside sneaking and uses a factor of 0.6. Modified distance uses an interpolated walk cycle. Modified speed is capped at one before the baby multiplier of 1.5.
- Base and modified swing durations are in seconds. Attack progress is a separate variable.
- The legacy main-hand counters use ticks. Remaining use time is in seconds unless the caller supplies a normalization range. A normalized countdown goes from the supplied value to zero. The elapsed and maximum use evaluators multiply tick counts by 20 in this version, despite the elapsed query's description mentioning seconds.
- Controller state time is in seconds. A state can specify an outgoing transition duration or a time-to-weight curve. A missing initial curve weight defaults to one. The shortest-path option applies to each rotation axis.

## Perlin choices and remaining checks

- The first-person player rig handles a right-handed empty hand and bow when the pack supplies the necessary layers and anchors. Other items, left-handed play and missing rigs use the existing hand renderer. Check classic and slim skins, equip transitions, offhand visibility and camera bob in a live session.
- The world and hand passes share local movement tracking. The walk counter uses rendered horizontal displacement and the existing eight-block discontinuity threshold. Exact movement smoothing, fire effects and remote sneak timing still need capture comparisons.
- Third-person crouch and riding corrections are limited to Java poses. Check swimming, gliding, riding and sneaking while a server clip is active. Held-item controller instances belong to each player view and hand. Check simultaneous users of identical bows and crossbows.
- Perlin uses the normal six-tick base swing and the local hand clock for modified duration. Remote effect modifiers, item-specific swing lengths, remote offhand selection and custom item use limits remain approximate.
- Controller fades retain the outgoing pose relative to earlier layers. This avoids repeating entry scripts and particle events. Compare interrupted fades, nested controllers and animated outgoing poses against live playback.
- Server animation requests retain their existing dispatch, replacement and blend-out rules. Stop expressions now see elapsed state time independently of looped clip time. Check replacement, explicit next states and replay seeks with a server. No packet format changes are required.

The focused fixtures are `attachable_selftest`, `molang_query_selftest` and `visual_defaults_selftest`. They cover evaluator behavior and style selection. Visual comparisons and end-to-end multiplayer tests remain separate.
