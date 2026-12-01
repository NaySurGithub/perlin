# Consolidated revision 4 mod API

This source tree must be built with the matching expanded revision 4 perlin-api repository. The unreleased revision 5 retained graphics and batch work has been consolidated into revision 4. Use capability discovery, not revision alone, for optional functionality.

New host implementations: `ModExtensionOps.cpp` (service registry, profiling, reload); `ModHostAutomation.cpp` (runtime resource layers, local actor updates, owned PCM voices and mixer, screen replacement, virtual offline sections and post effects); the corresponding resource, level, audio, screen and RHI renderer integration. Runtime ownership cleanup is registered with the mod manager. See `docs/EXTENSIONS.md` in the API repository for usage and explicit limitations.

Verification: SDK codegen, compatibility, host coverage and all nine API tests passed; standalone screen replacement and post effects planner tests passed. The post effects planner test also checks 50,000 legacy input combinations. Full native configuration remains blocked at the external mcbe_shaders download in the development environment. Audio device, resource reload, virtual chunk rendering, GPU shader compilation and real-world performance have not been end-to-end verified. No native binary is supplied.

The extended host dispatch test also passed: geometry, batches, service discovery, opt-in profiling, malformed requests, and asset path validation.
