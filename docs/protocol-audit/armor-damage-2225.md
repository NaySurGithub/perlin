# PlayerArmorDamage in Bedrock 26.60

Packet 149 carries an ordered list of armor slots and signed 16-bit absolute damage values. The active client dispatcher first checks that it has a local player with server-authoritative inventory. It then applies each entry in order. The item helper sign-extends the damage value and writes it to the stack's `Damage` integer tag. Repeated entries for the same slot replace the value. The handler sends no reply.

This was checked in the Bedrock 26.60 client using the packet factory and active dispatch entry, then by following the per-slot helper to the item tag write. Mojang documents the [packet layout](https://mojang.github.io/bedrock-protocol-docs/1.26.60/packets/player-armor-damage-packet/).

The Perlin application regression decodes a literal three-entry batch, checks the local armor changes, and verifies the signed value and unchanged stack ID in the next held-item transaction. It exercises the four ordinary player armor slots covered by Perlin. No runtime capture for specialized body-slot equipment was recorded.
