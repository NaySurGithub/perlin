# Network latency and weather rendering

## Networking

Native transports timestamp received batches and wake the ordered receive codec worker on data arrival. The worker is enabled after negotiation for the unencrypted Bedrock batch path (NetherNet already provides transport encryption). Stateful Bedrock encryption, handshake/codec transitions, and replay processing stay on their existing owner thread. Gameplay packet handlers, input packet generation, and tick sequencing remain on the existing game thread. The owner may decode the next batch itself when the worker is idle; it never waits for a worker's decode to complete. There is no added outbound batching interval or input send queue. The prepared batch queue uses backpressure and preserves FIFO order. Reliable traffic is never discarded to prioritize input.

Native NetherNet treats a buffered libdatachannel send as accepted, not rejected, and reports active connection RTT, route type and buffered bytes where available. Configured ICE servers are honored. Compression reuses per-thread codec state and AES-CTR encrypts/decrypts in place with reusable hash contexts.

`perlin.log` reports `[net-latency]` samples approximately every five seconds during a connection: transport RTT, jitter when available, route, MTU, retransmits, queued bytes, and rolling p50/p95/p99 arrival-to-dispatch, codec, dispatch, and transmit duration. Negative values indicate unavailable measurements. The ping API uses the active transport instead of sending separate probes. No simulated reduction of RTT or timestamp modification is used. Actual latency depends on the network, server, transport queues and game-thread scheduling. No relay service or automatic rerouting infrastructure is included. The worker is not enabled for web or stateful Bedrock cipher sessions.

## Weather

Rain/snow use Java-style distance fading, column orientation, randomized scrolling, render radii and lightmap color. Weather animation is independent of the daylight cycle. Standalone resource-pack overrides are preferred; default rain and snow tiles are extracted unmodified from Mojang's Java client JAR by the existing asset downloader. A versioned cache refresh installs the textures on existing clients. When assets are unavailable, original sparse procedural tiles are used; the Bedrock weather atlas is never stretched into precipitation columns. Weather uses a dedicated alpha-tested, straight-alpha fragment program with fog applied to RGB only. Precipitation height tests extend to the world ceiling and refresh nearby columns first under a fixed work budget without waiting for a chunk lock. Rain fog uses sky exposure; duplicate sky darkening is removed, and non-Overworld weather is suppressed. The bounded height refresh may take multiple frames after a teleport. Exact Java asset and shader parity requires a visual comparison, especially with resource packs and Java shader packs.

## Validation

New CTest targets: `network_latency_selftest`, `batch_codec_selftest`, `weather_visuals_selftest`. Existing input/fog tests remain available. The batch codec test should run with the project's miniz dependency in CI. Compare real-world p95/p99 queue latency and input-to-display measurements on the same server, hardware, FPS limit and render distance before and after changes; a lower transport ping alone does not establish lower input lag.
