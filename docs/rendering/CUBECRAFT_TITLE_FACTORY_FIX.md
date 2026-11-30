# Server JSON UI title factory compatibility

Base: the previously generated Perlin-Hive-Web-Storage-UI source archive. This is not a verified checkout of the exact Windows build in the supplied log.

The supplied CubeCraft UI pack uses title/subtitle factory variables in conditional control visibility, image paths and animations. Evaluating those conditions at library-load time, before the title instance exists, can instantiate unrelated controls and interpret ordinary title text as texture names.

The runtime now preserves conditions that reference runtime variables, applies conditional variable overrides in instance scope, and supplies title/subtitle text, alpha, timing and instance identity from HUD state. Title identity changes for new titles, not for subtitle updates. The visual capture harness can inject HUD title data and use the same factory callback as the client. No server-specific title rewriting or changes to authentication, network identity or anti-cheat behavior are included.

## Verification

- JSON UI library and layout self-tests, including new runtime factory scope/conditional variable tests: passed.
- TitleTextState self-test: passed.
- Linux GL visual capture harness: built successfully.
- With the supplied CubeCraft UI pack and a minimal wrapper, queue and game-found fixtures rendered the expected text and icon; an ordinary title rendered no unrelated custom controls; the transition fixture resolved its texture.
- Game selector, dynamic menu and voting fixtures emitted button actions. These captures lack the complete vanilla asset stack and native Minecraft font. Some vanilla references are missing and dynamic layout/spacing has not been verified against the live client.

The complete Windows client and an end-to-end CubeCraft session have not been tested. The supplied log separately reports a temporary server-enforced ban; rendering changes do not resolve it. No supplied server pack, game font, personal log, or captured server data is redistributed in this archive.
