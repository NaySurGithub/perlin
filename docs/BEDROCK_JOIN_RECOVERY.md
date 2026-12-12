# Bedrock join recovery

## Observed failures

The supplied protocol-2259 (1.26.70) log contains two independent cases:

- A direct NetherNet server logged successful login, StartGame, PlayerSpawn and 51 LevelChunk packets, with 256 blob misses and no ClientCacheMissResponse. Initialization never completed. The old cache timeout then generated thousands of subchunk requests for inline cached columns, despite those columns not advertising request mode. A later join to the same server received the missing blobs and completed.
- A Realm opened its reliable channel, negotiated packs, reached StartGame and received subchunk replies, then ICE entered Failed. Subsequent reconnects reused the original Realm network ID/signaling lease and downloaded the same packs again. The log does not prove why the remote ICE route failed.

## Changes

- Keep PlayerSpawn protocol acknowledgement separate from local collision/terrain readiness. An initial remote server that has already authorized spawn can receive SetLocalPlayerAsInitialized after the one-second compatibility grace period even when a partial terrain stream has stalled. Gameplay remains gated on the real spawn footprint. Embedded singleplayer retains its stricter terrain gate.
- Do not turn an expired inline-column blob request into a SubchunkRequest. Keep outstanding blob hashes deduplicated, give the cache response time to arrive, and recover from an exhausted wait with a new cache-disabled login. A cached subchunk response awaiting its blob is not treated as an unanswered subchunk request. Limit outstanding subchunk slots during joining and normal play.
- Detect a 45-second initial spawn progress stall rather than counting unrelated chat/entity packets as progress. Distinguish zero columns from incomplete spawn terrain in the loading screen, and do not require unrelated distant meshes to finish before showing the world.
- Retry a recoverable pre-StartGame failure once, then use the existing bounded UI rejoin policy for a dropped live session. Resolve a new Realm endpoint and signaling lease; keep the selected direct HTTP/HTTPS route on same-target reconnect. Explicit game-level rejection remains a rejection, not a transport retry.
- Preserve the same signaling inbox during the transition from negotiation to an open data channel, including already queued candidates and subsequent trickle ICE. Retire old peer connections and expose ICE/channel/send errors instead of an undifferentiated transport closure. Do not print the remote SDP credentials.
- Bound resource-pack outstanding data to approximately 512 KiB (at most 100 requests; at least one chunk). Record the offered and received sizes of a successfully downloaded pack when they differ so a retry does not download a complete validated archive again. Require successful pack completion/cache-status sends before marking those negotiation steps complete.
- Stop the old receive/chunk workers before changing transport and reset their generation and world state before starting the new connection.

These are interoperability and recovery changes, not a claim that all protocol timing or transport internals match the current native client. The fallback grace periods, request limits and watchdog are Perlin policies.

## Native reference

The supplied Windows executable and PDB were inspected statically without executing the binary. Their CodeView GUID (`0353b4a9-3eaa-e2e2-4c4c-44205044422e`), age (1), and PE section headers match. The supplied symbols are for the 26.51 reference; the failing log and current codec are 26.70. The mapped `LegacyClientNetworkHandler` StartGame handler directly calls `LocalPlayer::requestChunkRadius`; its ClientCacheMissResponse handler calls `ClientBlobCache::Cache::{hasClientRequestedBlobId,recordReceivedBlobId,hasClientRecentlyRequestedBlobId}`. The PlayStatus and pack-data handler symbols are also present. This evidence supports the lifecycle/cache separation, but it does not establish exact 26.70 timing or the cause of the ICE failure.

## Verification

Passed in the Linux development environment:

- `nethernet_signal_selftest` (including queued/live/reentrant candidate delivery and stale connection ID filtering).
- `pack_download_retry_selftest` (including mismatched offer size reuse, changed-offer rejection, and bounded Realm-sized pack window), against generated protocol 2259 types.
- Standalone compiled assertions for the updated spawn and request-limit policies.
- Session source ownership, Windows SDK identifier, portability and layer checks.

The full client and integrated chunk-pipeline test were not built: CMake configuration failed fetching `perlin-api` because GitHub DNS was unavailable. Windows and live Realm/server joins were not run. No proprietary executable/PDB or user log is included in the source archive.

## Manual regression checklist

1. Join SWIM with a cold blob cache, then disconnect and join with a warm cache. Confirm cache status is sent once, the server-authorized spawn receives exactly one initialization ACK, and the loading UI clears only after local terrain is available.
2. Join a pack-heavy Realm with cold packs, then rejoin with warm packs. Confirm packs are not requested again when the offer/validated archive agree. Simulate a lost connection during pack download and during terrain loading. A recoverable failure should resolve a new Realm endpoint/signaling lease, not reuse the old one.
3. Join direct servers with custom HTTP/HTTPS signaling ports. Rejoin after a dropped connection and verify the selected route survives. Test a real server Transfer to a different destination, which should resolve a new route.
4. Test an explicit server kick and version mismatch: they should display the server rejection, not loop through transport retries. Verify singleplayer and normal dimension-change terrain gates still work.
