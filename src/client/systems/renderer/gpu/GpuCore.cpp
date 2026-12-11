#include "client/systems/renderer/gpu/UiTexturePolicy.hpp"
#include "render/UiPrimitives.hpp"
#include "client/systems/renderer/gpu/GpuCore.hpp"
#include "util/GraphicsDebugger.hpp"
#include "util/FrameIdSet.hpp"
#include "client/systems/renderer/gpu/SubmissionPlanning.hpp"
#include "client/systems/renderer/gpu/StagingCopyRuns.hpp"
#include <filesystem>

#include "util/Log.hpp"
#include "client/systems/renderer/gpu/SafeMode.hpp"
#include <algorithm>
#include <unordered_set>
#include <cstdio>
#include <cstdlib>
#include <tuple>
#include <numeric>
#include <limits>
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#include <emscripten/html5.h>
#include <emscripten/html5_webgl.h>

// clang-format off
EM_JS(void, perlin_web_gpu_submit_frame, (), {
    if (Module['perlinWebGpuSubmitFrame']) Module['perlinWebGpuSubmitFrame']();
});
// clang-format on
// clang-format off
EM_JS(void, perlin_web_frame_presented, (), {
    if (Module['perlinFramePresented']) Module['perlinFramePresented']();
});
// clang-format on
#endif

#if defined(__EMSCRIPTEN__) && defined(CONDUIT_HAS_GLES)
#if !defined(CONDUIT_WEBGL_INDEX_BUFFER_ABI) || CONDUIT_WEBGL_INDEX_BUFFER_ABI < 2
#error "WebGL needs the corrected Conduit index-buffer backend. Set PERLIN_CONDUIT_DIR to the updated Conduit checkout."
#endif
#endif

namespace perlin::gpu {
    using namespace conduit;

    namespace {
#ifdef __EMSCRIPTEN__
        // Check the actual browser surface, not just the swapchain descriptor.
        // The latter can report a successful resize while the drawing buffer
        // is still at a previous extent (e.g. docking Chrome DevTools).
        bool BrowserCanvasMatches(uint32_t w, uint32_t h, api backend) {
            int cw = 0, ch = 0;
            if (emscripten_get_canvas_element_size("#canvas", &cw, &ch) != EMSCRIPTEN_RESULT_SUCCESS)
                return false;
            if (cw != static_cast<int>(w) || ch != static_cast<int>(h)) {
                if (emscripten_set_canvas_element_size("#canvas", static_cast<int>(w), static_cast<int>(h)) != EMSCRIPTEN_RESULT_SUCCESS ||
                    emscripten_get_canvas_element_size("#canvas", &cw, &ch) != EMSCRIPTEN_RESULT_SUCCESS)
                    return false;
            }
            int bw = cw, bh = ch;
#ifdef CONDUIT_HAS_GLES
            if (backend == api::gles) {
                const auto ctx = emscripten_webgl_get_current_context();
                if (ctx <= 0 || emscripten_webgl_get_drawing_buffer_size(ctx, &bw, &bh) != EMSCRIPTEN_RESULT_SUCCESS)
                    return false;
            }
#endif
            const bool ok = cw == static_cast<int>(w) && ch == static_cast<int>(h) &&
                            bw == static_cast<int>(w) && bh == static_cast<int>(h);
            // Only report actual size changes, including disagreements.
            static std::tuple<uint32_t, uint32_t, int, int, int, int> last{};
            const auto actual = std::tuple{w, h, cw, ch, bw, bh};
            if (last != actual) {
                last = actual;
                Log("display", "web surface requested {}x{}, canvas {}x{}, drawing buffer {}x{}{}",
                    w, h, cw, ch, bw, bh, ok ? "" : " (waiting for resize)");
            }
            return ok;
        }
#endif
        template<class Options> void ApplyPipelineWorkers(Options& options, uint32_t count) {
            // Newer Conduit versions accept an explicit worker budget; retain
            // compatibility with older separate checkouts.
            if constexpr (requires { options.pipeline_threads = count; })
                options.pipeline_threads = count;
        }
        uint64_t AlignUp(uint64_t v, uint64_t a) {
            return a ? (v + a - 1) / a * a : v;
        }

        constexpr uint64_t kMinAsyncBytes = 256ull << 10;
        // The transfer path owns these resources only at the frame-start boundary.
        // Exclude writable GPU resources and resources with unknown ownership.
        bool TransferReadState(state s) {
            return s == state::vertex_buffer || s == state::index_buffer || s == state::shader_read ||
                s == state::shader_read_other || s == state::shader_read_fragment ||
                s == state::uniform_buffer || s == state::indirect_argument;
        }

        uint32_t TextureSlices(const texture_desc& desc, uint32_t mip) {
            switch (desc.dim) {
                case texture_dim::cube: return 6;
                case texture_dim::tex2d_array: return std::max(1u, desc.depth_or_layers);
                case texture_dim::tex3d: return std::max(1u, desc.depth_or_layers >> mip);
                default: return 1;
            }
        }

        // The public WriteTexture interface describes texel coordinates, with
        // layer denoting Z for volume textures. Staging uses rows of format blocks.
        bool AlignedRegion(uint32_t origin, uint32_t n, uint32_t full, uint64_t step) {
            if (!n || origin > full || n > full - origin) return false;
            return step ? origin % step == 0 && (n % step == 0 || n == full - origin)
                        : origin == 0 && n == full;
        }

        buffer_texture_copy ImageRegion(const Gpu::ImageWrite& w, const texture_desc& desc, uint64_t offset) {
            buffer_texture_copy r{};
            r.buffer_offset = offset; r.buffer_row_pitch = w.rowBytes;
            r.mip = w.mip; r.layer = w.layer;
            if (desc.dim == texture_dim::tex3d) { r.z = w.layer; r.layer = 0; }
            r.x = w.x; r.y = w.y; r.width = w.width; r.height = w.height;
            return r;
        }

        bool TextureWriteLess(const Gpu::ImageWrite* a, const Gpu::ImageWrite* b) {
            return std::tie(a->texture.value, a->mip, a->layer, a->x, a->y) <
                   std::tie(b->texture.value, b->mip, b->layer, b->x, b->y);
        }
        // Each subresource is independent. The sweep handles large disjoint
        // atlas workloads without the old conservative 8192-comparison cutoff.
        bool TextureWritesOverlap(std::span<const Gpu::ImageWrite* const> writes) {
            for (size_t first = 0; first < writes.size();) {
                size_t end = first + 1;
                while (end < writes.size() && writes[end]->mip == writes[first]->mip &&
                       writes[end]->layer == writes[first]->layer) ++end;
                if (submission::OverlappingRects(writes.subspan(first, end - first))) return true;
                first = end;
            }
            return false;
        }

        void Mix(size_t& h, uint64_t v) {
            h ^= static_cast<size_t>(v) + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
        }

        const VertexLayoutInfo kLayouts[static_cast<size_t>(VertexLayout::Count)] = {

            {48,
             {{{0, 0, format::rgb32_float, 0},
               {2, 0, format::rgba8_unorm, 12},
               {4, 0, format::rg32_float, 16},
               {5, 0, format::rgba8_unorm, 24},
               {1, 0, format::rgba8_unorm, 28},
               {8, 0, format::r32_float, 32},
               {9, 0, format::rg32_float, 36},
               {10, 0, format::r32_float, 44}}},
             8},
            {12, {{{0, 0, format::rgb32_float, 0}}}, 1},
            {16, {{{0, 0, format::rgb32_float, 0}, {2, 0, format::rgba8_unorm, 12}}}, 2},
            {20, {{{0, 0, format::rgb32_float, 0}, {4, 0, format::rg32_float, 12}}}, 2},
            {24,
             {{{0, 0, format::rgb32_float, 0}, {2, 0, format::rgba8_unorm, 12}, {4, 0, format::rg32_float, 16}}},
             3},
            {24,
             {{{0, 0, format::rgb32_float, 0},
               {2, 0, format::rgba8_unorm, 12},
               {4, 0, format::rg32_float, 16},
               {8, 1, format::rgba32_float, 0},
               {9, 1, format::rgba32_float, 16},
               {10, 1, format::rgba32_float, 32},
               {11, 1, format::rgba32_float, 48},
               {12, 1, format::rgba32_float, 64},
               {13, 1, format::rgba32_float, 80},
               {14, 1, format::rgba32_float, 96},
               {15, 1, format::rgba32_float, 112}}},
             11,
             sizeof(UiInstance)},
            {kCompactVertexBytes,
             {{{0, 0, format::rgb32_float, 0},
               {2, 0, format::rgba8_unorm, 12},
               {4, 0, format::rg32_float, 16},
               {5, 0, format::rgba8_unorm, 24}}},
             4},
            {kHalfUvVertexBytes,
             {{{0, 0, format::rgb32_float, 0},
               {2, 0, format::rgba8_unorm, 12},
               {4, 0, format::rg16_float, 16},
               {5, 0, format::rgba8_unorm, 20}}},
             4},
            {12, {{{0, 0, format::rgb32_float, 0},
                   {2, 1, format::rgba8_unorm, 48}, {4, 1, format::rgba32_float, 52},
                   {8, 1, format::rgb32_float, 0}, {9, 1, format::rgb32_float, 12},
                   {10, 1, format::rgb32_float, 24}, {11, 1, format::rgb32_float, 36}}},
             7, sizeof(ParticleInstance)},
            {kHalfPositionVertexBytes,
             {{{0, 0, format::rgba16_float, 0},
               {2, 0, format::rgba8_unorm, 8},
               {4, 0, format::rg16_float, 12},
               {5, 0, format::rgba8_unorm, 16}}},
             4},
        };
    }

    const VertexLayoutInfo& LayoutInfo(VertexLayout layout) {
        return kLayouts[static_cast<size_t>(layout)];
    }

    uint32_t FormatBytes(conduit::format format) {
        return get_format_info(format).bytes_per_block;
    }

    std::array<uint64_t, 4> PipelineKey::Pack() const {
        const auto u = [](auto v) { return static_cast<uint64_t>(static_cast<uint32_t>(v)); };
        std::array<uint64_t, 4> out{};
        out[0] = u(program) | (u(layout) << 16) | (u(cull) << 24) | (u(front) << 28) | (u(depthTest) << 32) |
                 (u(depthWrite) << 33) | (u(blend) << 34) | (u(alphaToCoverage) << 35) | (u(depthOp) << 36) |
                 (u(mask) << 40) | (u(color) << 48);
        out[1] = u(srcColor) | (u(dstColor) << 8) | (u(srcAlpha) << 16) | (u(dstAlpha) << 24) |
                 (u(depth) << 32) | (static_cast<uint64_t>(static_cast<uint16_t>(biasConstant)) << 48);
        out[2] = static_cast<uint64_t>(static_cast<uint16_t>(biasSlope)) | (u(alphaOp) << 16) |
                 (u(colorCount) << 24) | (u(color1) << 32);
        out[3] = u(color2);
        return out;
    }

    size_t PipelineKeyHash::operator()(const PipelineKey& k) const {
        size_t h = 0;
        for (uint64_t v : k.Pack())
            Mix(h, v);
        return h;
    }

    size_t TextureSetHash::operator()(const TextureSet& s) const {
        size_t h = s.indexedAtlas ? 1 : 0;
        for (size_t i = 0; i < kTextureSlots; i++) {
            if (!s.texture[i] && s.sampler[i] == SamplerKind{}) continue;
            Mix(h, i);
            Mix(h, s.texture[i].value);
            Mix(h, static_cast<uint64_t>(s.sampler[i]));
        }
        return h;
    }

    bool Arena::Create(conduit::device& device, uint32_t elements, uint32_t bytes, buffer_usage usage,
                       const char* name) {
        buffer_desc bd;
        bd.size = static_cast<uint64_t>(elements) * bytes;
        bd.usage = usage | buffer_usage::copy_dst | buffer_usage::copy_src;
        bd.memory = memory_class::gpu_only;
        bd.name = name;
        buffer = device.create_buffer(bd);
        if (!buffer)
            return false;
        this->usage = usage;
        this->name = name;
        elementBytes = bytes;
        state = has(usage, buffer_usage::index) ? state::index_buffer : state::vertex_buffer;
        ranges.Reset(elements);
        return true;
    }

    bool Arena::Rebuild(conduit::device& device) {
        buffer_desc bd;
        bd.size = Bytes();
        bd.usage = usage | buffer_usage::copy_dst | buffer_usage::copy_src;
        bd.memory = memory_class::gpu_only;
        bd.name = name;
        buffer = device.create_buffer(bd);
        return static_cast<bool>(buffer);
    }

    void Arena::Destroy(conduit::device& device) {
        if (buffer)
            device.destroy(buffer);
        buffer = {};
        ranges.Reset(0);
    }

    Gpu::~Gpu() {
        Shutdown();
    }

    bool Gpu::Init(const GpuSettings& s, std::span<const uint8_t> shaderPack, std::string* error) {
        const auto fail = [&](const std::string& why) {
            if (error)
                *error = why;
            return false;
        };
        settings = s;
        settings.indexedAtlas = s.indexedAtlas && SafeModeLevel().load() == 0;
        indexedAtlasEnabled = false;
        ringStorage = !SeparateIndexBuffers();
#ifdef __EMSCRIPTEN__
        if (SeparateIndexBuffers()) Log("gpu", "WebGL index-buffer contract v2: dedicated transient index ring");
#endif
        instance_options io;
        io.app_name = "Perlin";
        io.validation = s.validation;
        io.crash_diagnostics = CrashDiagnostics().load();
        io.hooks = s.hooks;
        instance = create_instance(s.api, io);
        if (!instance || instance->adapters().empty())
            return fail(std::string(api_name(s.api)) + " is not available on this machine");

        device_options dop;
        dop.adapter_index = s.adapterIndex;
        dop.validation = s.validation;
        dop.state_validation = s.validation;
        dop.frames_in_flight = std::max(1u, s.framesInFlight);
        dop.hooks = s.hooks;
        // The adapter identity must come from this instance, not the earlier probe.
        std::vector<uint8_t> persisted;
        pipelineCacheKey = "perlin-pipeline-v2/" + std::to_string(submission::Digest(shaderPack));
        savedCacheDigest = 0;
        savedCacheSize = 0;
        if (!s.pipelineCachePath.empty() && s.adapterIndex < instance->adapters().size() && !gfxdebug::Attached()) {
            persisted = conduit::load_pipeline_cache(s.pipelineCachePath, instance->adapters()[s.adapterIndex],
                                                      pipelineCacheKey);
            savedCacheSize = persisted.size();
            savedCacheDigest = submission::Digest(persisted);
        }
        dop.pipeline_cache_data = persisted.empty() ? s.pipelineCache : std::span<const uint8_t>(persisted);
#ifndef __EMSCRIPTEN__
        dop.cache_gles_program_binaries = !s.pipelineCachePath.empty() && !gfxdebug::Attached();
#endif
        // Runtime shader packs can use draw IDs, so do not enable global driver-side merging.
        dop.merge_adjacent_indirect_draws = false;
        dop.async_pipelines = s.asyncPipelines && !s.offscreen && !gfxdebug::Attached();
        dop.allow_async_compute = s.allowAsyncCompute;
        ApplyPipelineWorkers(dop, s.pipelineThreads);
        settings.ringChunkBytes = std::clamp<uint64_t>(s.ringChunkBytes, 1ull << 20, 16ull << 20);
        device = instance->create_device(dop);
        if (!device)
            return fail("could not create a " + std::string(api_name(s.api)) + " device");
        settings.framesInFlight = dop.frames_in_flight;
        // Cache bytes are borrowed only during create_device.
        settings.pipelineCache = {};
        const auto& caps = device->caps();
        const bool queueSafe = !s.validation && !gfxdebug::Attached() && SafeModeLevel().load() == 0 &&
            (s.api == api::none || caps.adapter.type != adapter_type::cpu);
        settings.asyncFreshUploads = (s.asyncFreshUploads || s.asyncLiveUploads) && queueSafe &&
            caps.features.dedicated_copy_queue && caps.features.gpu_queue_waits &&
            (s.api == api::vulkan || s.api == api::d3d12 || s.api == api::none);
        settings.parallelUploads = s.parallelUploads && settings.asyncFreshUploads &&
            (s.api == api::vulkan || s.api == api::none);
        settings.parallelSceneRecording = s.parallelSceneRecording && queueSafe && (s.api == api::vulkan || s.api == api::d3d12);
        if (settings.asyncFreshUploads) {
            transferFence = device->create_fence();
            settings.asyncFreshUploads = static_cast<bool>(transferFence);
            transferSlots.resize(settings.framesInFlight);
            settings.parallelUploads &= settings.asyncFreshUploads;
        }

        settings.asyncLiveUploads = s.asyncLiveUploads && settings.asyncFreshUploads;
        if (settings.asyncLiveUploads) {
            transferReleaseFence = device->create_fence();
            settings.asyncLiveUploads = static_cast<bool>(transferReleaseFence);
        }
        // Vulkan uses concurrent sharing. DX12 uses explicit intra-list barriers
        // and queue fences for cross_queue buffers, without shared CPU state tracking.
        settings.asyncTerrainCompute = s.asyncTerrainCompute && s.allowAsyncCompute && queueSafe &&
            (s.api == api::vulkan || s.api == api::d3d12 || s.api == api::none) && computeChain.init(*device);

        packBytes.assign(shaderPack.begin(), shaderPack.end());
        std::string packError;
        if (!library.load(packBytes, &packError))
            return fail("shader pack: " + packError);
        target = shader_library::target_for(s.api);
        if (s.api == conduit::api::none) {
            const auto& all = library.programs();
            const auto has = [&](shader_target t) {
                for (const auto& p : all)
                    for (shader_stage st : {shader_stage::vertex, shader_stage::fragment, shader_stage::compute})
                        if (!library.code(p, st, t).empty())
                            return true;
                return false;
            };
            if (!has(target))
                for (int t = 0; t < static_cast<int>(shader_target::count); t++)
                    if (has(static_cast<shader_target>(t))) {
                        target = static_cast<shader_target>(t);
                        break;
                    }
        }

        const bool indexedSupported = IndexedAtlasSupported(Api(), Caps(), library.texture_slots().size(), settings.indexedAtlas);
        const auto& programs = library.programs();
        vertexShaders.assign(programs.size(), {});
        fragmentShaders.assign(programs.size(), {});
        for (size_t i = 0; i < programs.size(); i++) {
            if (programs[i].name.ends_with(kAtlasVariantSuffix) && !indexedSupported) continue;
            uniformRangeBytes =
                std::max(uniformRangeBytes, static_cast<uint32_t>(AlignUp(programs[i].uniform_bytes, 256)));
            for (shader_stage stage : {shader_stage::vertex, shader_stage::fragment}) {
                const auto code = library.code(programs[i], stage, target);
                if (code.empty())
                    continue;
                shader_desc sd;
                sd.stage = stage;
                sd.format = shader_library::format_for(target);
                sd.code = code;
                sd.entry = shader_library::entry_for(stage, target);
                sd.name = programs[i].name.c_str();
                (stage == shader_stage::vertex ? vertexShaders : fragmentShaders)[i] =
                    device->create_shader(sd);
            }
        }
        if (library.texture_slots().size() > kTextureSlots ||
            std::ranges::any_of(library.texture_slots(), [](const auto& slot) { return slot.slot >= kTextureSlots; }))
            return fail("shader pack has more texture slots than the renderer binds");
        if (!BuildLayouts())
            return fail("could not create the bind layouts");
        BuildSamplers();

        {
            const uint32_t pixel[2] = {0xFFFFFFFFu, 0xFFFFFFFFu};
            texture_desc td;
            td.format = format::rgba8_unorm;
            td.width = td.height = 1;
            td.usage = texture_usage::sampled | texture_usage::copy_dst;
            td.name = "white";
            white2d = CreateSampled(td);
            WriteTexture(white2d, 0, 0, 0, 1, 1, pixel);
            td.dim = texture_dim::tex2d_array;
            td.depth_or_layers = 2;
            td.name = "whiteArray";
            whiteArray = CreateSampled(td);
            WriteTexture(whiteArray, 0, 0, 0, 1, 1, pixel);
            WriteTexture(whiteArray, 1, 0, 0, 1, 1, pixel);
            if (indexedPipelineLayout && std::ranges::any_of(indexedVariants, [](int id) { return id >= 0; })) {
                indexedAtlasTable = std::make_unique<IndexedAtlasTable>();
                if (!indexedAtlasTable->Init(whiteArray)) {
                    indexedAtlasTable.reset();
                    indexedVariants.clear();
                }
            }
            SetIndexedAtlasEnabled(settings.indexedAtlas);
            Log("gpu", "terrain atlas: {}", indexedAtlasEnabled ? "indexed descriptors (automatic)" : "compatibility bindings");
        }

        rings.assign(settings.framesInFlight, {});
        ringGroups.assign(settings.framesInFlight, {});
        ringCursor.assign(settings.framesInFlight, 0);
        indexRingCursor.assign(settings.framesInFlight, 0);

        surfaceResize = {};
        targetWidth = std::max(1u, s.width);
        targetHeight = std::max(1u, s.height);
        if (s.offscreen) {
            targetFormat = format::rgba8_unorm;
            texture_desc td;
            td.format = targetFormat;
            td.width = targetWidth;
            td.height = targetHeight;
            td.usage = texture_usage::color_target | texture_usage::copy_src | texture_usage::sampled;
            td.name = "offscreen target";
            offscreen = device->create_texture(td);
        } else {
            swapchain_desc sc;
            sc.window = s.window;
            sc.width = targetWidth;
            sc.height = targetHeight;
            sc.image_count = std::max(2u, settings.framesInFlight + 1);
            sc.present = s.present;
            sc.hdr = s.hdr;
            sc.allow_sampling = true;
            swapchainLifetime = settings.windowLifetime;
            swapchain = device->create_swapchain(sc);
            if (!swapchain)
                return fail("could not create the swapchain");
            RefreshSurfaceExtent();
            Log("display", "swapchain requested {}x{}, actual {}x{}", sc.width, sc.height, targetWidth, targetHeight);
        }
        surfaceResize.Complete({std::max(1u, s.width), std::max(1u, s.height)}, true);
        return true;
    }

    void Gpu::SavePipelineCache() {
        if (!device || settings.pipelineCachePath.empty() || !device->caps().features.pipeline_cache_blob ||
            gfxdebug::Attached())
            return;
        const auto blob = device->serialize_pipeline_cache();
        if (blob.empty())
            return;
        const uint64_t digest = submission::Digest(blob);
        if (savedCacheSize == blob.size() && savedCacheDigest == digest)
            return;
        std::error_code ec;
        const auto parent = std::filesystem::path(settings.pipelineCachePath).parent_path();
        if (!parent.empty())
            std::filesystem::create_directories(parent, ec);
        if (conduit::save_pipeline_cache_blob(settings.pipelineCachePath, device->caps().adapter, pipelineCacheKey, blob)) {
            savedCacheSize = blob.size();
            savedCacheDigest = digest;
        }
    }

    void Gpu::Shutdown() {
        if (!device)
            return;
        // A pending, unsubmitted list cannot outlive the device. Frame-start
        // normally consumes it before any frame graphics work is recorded.
        deferredTerrainCompute = nullptr;
        device->wait_idle();
        computeChain.shutdown();
        uploadRecorder.reset();
        for (auto& slot : transferSlots)
            if (slot.buffer) device->destroy(slot.buffer);
        transferSlots.clear();
        if (transferFence) device->destroy(transferFence);
        if (transferReleaseFence) device->destroy(transferReleaseFence);
        transferFence = {};
        transferReleaseFence = {};
        transferValue = transferReleaseValue = 0;
        freshBuffers.clear();
        DestroyScatterPipeline();
        ClearPipelines();
        for (auto& [set, group] : textureGroups)
            device->destroy(group);
        textureGroups.clear();
        recentTextureGroups.Clear();
        for (const bind_group_handle& g : retiredGroups)
            device->destroy(g);
        retiredGroups.clear();
        ReleaseRings();
        for (sampler_handle& s : samplers)
            if (s)
                device->destroy(s);
        samplers = {};
        for (auto* list : {&vertexShaders, &fragmentShaders}) {
            for (shader_handle h : *list)
                if (h)
                    device->destroy(h);
            list->clear();
        }
        for (texture_handle* t : {&white2d, &whiteArray, &offscreen})
            if (*t) {
                device->destroy(*t);
                *t = {};
            }
        if (indexedPipelineLayout) device->destroy(indexedPipelineLayout);
        if (indexedTextureLayout) device->destroy(indexedTextureLayout);
        indexedPipelineLayout = {};
        indexedTextureLayout = {};
        indexedVariants.clear();
        indexedAtlasTable.reset();
        indexedAtlasEnabled = false;
        if (pipelineLayout)
            device->destroy(pipelineLayout);
        if (uniformLayout)
            device->destroy(uniformLayout);
        if (textureLayout)
            device->destroy(textureLayout);
        pipelineLayout = {};
        uniformLayout = textureLayout = {};
        swapchain.reset();
        swapchainLifetime.reset();
        settings.windowLifetime.reset();
        webGpuSurfaceImage = {};
        device->wait_idle();
        device.reset();
        instance.reset();
        textureStates.clear();
        bufferStates.clear();
        decltype(pendingBytes)().swap(pendingBytes);
        pendingPeak = 0;
        pendingLowFrames = 0;
        bufferWrites.clear();
        imageWrites.clear();
        scatterWrites.clear();
        scatterTexels.clear();
        scatterStaged.clear();
        frameOpen = false;
        liveUploadWindow = false;
    }

    bool Gpu::BuildLayouts() {
        std::vector<bind_layout_entry> uniformEntries{
            {0, binding_type::uniform_buffer_dynamic, shader_stage::all, 1, texture_dim::tex2d}};
        std::vector<bind_layout_entry> textureEntries;
        for (const texture_slot& s : library.texture_slots()) {
            textureEntries.push_back({s.slot * 2, binding_type::sampled_texture,
                                      shader_stage::fragment | shader_stage::vertex, 1,
                                      s.array ? texture_dim::tex2d_array : texture_dim::tex2d, !s.unfilterable});
            textureEntries.push_back({s.slot * 2 + 1, binding_type::sampler,
                                      shader_stage::fragment | shader_stage::vertex, 1, texture_dim::tex2d,
                                      !s.unfilterable});
        }
        bind_layout_desc uld;
        uld.entries = uniformEntries;
        uld.name = "uniforms";
        bind_layout_desc tld;
        tld.entries = textureEntries;
        tld.name = "textures";
        uniformLayout = device->create_bind_layout(uld);
        textureLayout = device->create_bind_layout(tld);
        pipeline_layout_desc pld;
        pld.sets[0] = uniformLayout;
        pld.sets[1] = textureLayout;
        pld.name = "standard";
        pipelineLayout = device->create_pipeline_layout(pld);
        if (!uniformLayout || !textureLayout || !pipelineLayout) return false;
        if (!IndexedAtlasSupported(Api(), Caps(), library.texture_slots().size(), settings.indexedAtlas)) return true;
        if (!std::ranges::any_of(library.programs(), [&](const auto& program) {
                const size_t i = &program - library.programs().data();
                return program.name.ends_with(kAtlasVariantSuffix) && vertexShaders[i] && fragmentShaders[i];
            })) return true;
        // A separate layout avoids adding descriptors or changing compatibility
        // for non-terrain programs and legacy/custom shader packs.
        for (size_t i = 0; i < kAtlasSlots.size(); ++i) {
            const auto* slot = library.find_texture(kAtlasNames[i]);
            if (!slot || slot->slot != kAtlasSlots[i] || !slot->array || slot->unfilterable) return true;
        }
        auto indexedEntries = textureEntries;
        std::erase_if(indexedEntries, [](const auto& e) {
            return IsAtlasSlot(e.binding / 2) && e.binding != 1;
        });
        indexedEntries.push_back({kAtlasTableBinding, binding_type::sampled_texture,
                                  shader_stage::fragment | shader_stage::vertex, kAtlasTableCount, texture_dim::tex2d_array});
        indexedTextureLayout = device->create_bind_layout({indexedEntries, "indexed terrain textures"});
        if (!indexedTextureLayout) return true;
        pld.sets[1] = indexedTextureLayout;
        pld.name = "indexed terrain";
        indexedPipelineLayout = device->create_pipeline_layout(pld);
        if (!indexedPipelineLayout) return true;
        indexedVariants.assign(library.programs().size(), -1);
        for (size_t i = 0; i < library.programs().size(); ++i) {
            const auto& name = library.programs()[i].name;
            if (name.ends_with(kAtlasVariantSuffix)) continue;
            const int variant = Program(name + std::string(kAtlasVariantSuffix));
            if (variant >= 0 && vertexShaders[variant] && fragmentShaders[variant]) indexedVariants[i] = variant;
        }
        return true;
    }

    void Gpu::BuildSamplers() {
        const auto make = [&](filter f, address_mode a, bool mips) {
            sampler_desc sd;
            sd.min = sd.mag = f;
            sd.mip = mips ? filter::linear : filter::nearest;
            sd.u = sd.v = sd.w = a;
            sd.max_lod = mips ? 1000.0f : 0.0f;
            return device->create_sampler(sd);
        };
        samplers[static_cast<size_t>(SamplerKind::PointClamp)] =
            make(filter::nearest, address_mode::clamp, false);
        samplers[static_cast<size_t>(SamplerKind::PointRepeat)] =
            make(filter::nearest, address_mode::repeat, false);
        samplers[static_cast<size_t>(SamplerKind::LinearClamp)] =
            make(filter::linear, address_mode::clamp, false);
        samplers[static_cast<size_t>(SamplerKind::LinearRepeat)] =
            make(filter::linear, address_mode::repeat, false);
        samplers[static_cast<size_t>(SamplerKind::LinearMipRepeat)] =
            make(filter::linear, address_mode::repeat, true);
        samplers[static_cast<size_t>(SamplerKind::LinearMipClamp)] =
            make(filter::linear, address_mode::clamp, true);
        {
            sampler_desc sd;
            sd.min = sd.mag = filter::nearest;
            sd.mip = filter::linear;
            sd.u = sd.v = sd.w = address_mode::clamp;
            samplers[static_cast<size_t>(SamplerKind::PointMipClamp)] = device->create_sampler(sd);
            sd.u = sd.v = address_mode::repeat;
            samplers[static_cast<size_t>(SamplerKind::PointMipRepeat)] = device->create_sampler(sd);
        }
    }

    int Gpu::Program(std::string_view name) const {
        const auto* program = library.find(name);
        return program ? static_cast<int>(program - library.programs().data()) : -1;
    }

    std::vector<PipelineKey> Gpu::PipelineKeys() const {
        std::vector<PipelineKey> keys;
        keys.reserve(pipelines.size());
        for (const auto& [key, handle] : pipelines)
            if (handle.value != 0)
                keys.push_back(key);
        return keys;
    }

    bool Gpu::PipelineReady(const PipelineKey& key) {
        return device->get_pipeline_status(Pipeline(key)) == pipeline_status::ready;
    }

    pipeline_handle Gpu::Pipeline(const PipelineKey& key) {
        const auto packed = key.Pack();
        if (lastPipelineValid && lastPipelineKey == packed) return lastPipeline;
        lastPipelineKey = packed;
        lastPipelineValid = true;
        lastPipeline = {};
        if (const auto it = pipelines.find(key); it != pipelines.end())
            return lastPipeline = it->second;
        pipeline_handle handle;
        const size_t program = key.program;
        if (program < vertexShaders.size() && vertexShaders[program] && fragmentShaders[program]) {
            graphics_pipeline_desc gd;
            gd.vertex = vertexShaders[program];
            gd.fragment = fragmentShaders[program];
            gd.layout = library.programs()[program].name.ends_with(kAtlasVariantSuffix) ? indexedPipelineLayout : pipelineLayout;
            if (!gd.layout) return {};
            const VertexLayoutInfo& layout = LayoutInfo(key.layout);
            gd.streams[0] = {layout.stride, vertex_step::vertex};
            gd.stream_count = 1;
            if (layout.instanceStride) {
                gd.streams[1] = {layout.instanceStride, vertex_step::instance};
                gd.stream_count = 2;
            }
            for (uint32_t i = 0; i < layout.attributeCount; i++)
                gd.attributes[i] = layout.attributes[i];
            gd.attribute_count = layout.attributeCount;
            gd.raster.cull = key.cull;
            gd.raster.front_face = key.front;
            gd.raster.depth_bias_constant = key.biasConstant / 100.0f;
            gd.raster.depth_bias_slope = key.biasSlope / 100.0f;
            gd.depth_stencil.depth_test = key.depthTest;
            gd.depth_stencil.depth_write = key.depthWrite;
            gd.depth_stencil.depth_compare = key.depthOp;
            gd.blend.alpha_to_coverage = key.alphaToCoverage;
            blend_target& bt = gd.blend.targets[0];
            bt.enable = key.blend;
            bt.src_color = key.srcColor;
            bt.dst_color = key.dstColor;
            bt.src_alpha = key.srcAlpha;
            bt.dst_alpha = key.dstAlpha;
            bt.alpha_op = key.alphaOp;
            bt.write_mask = key.mask;
            if (key.color != format::unknown) {
                gd.color_formats[0] = key.color;
                gd.color_count = 1;
            }

            if (key.colorCount > 1 && key.color1 != format::unknown) {
                gd.color_formats[1] = key.color1;
                gd.color_count = 2;
            }
            if (key.colorCount > 2 && key.color2 != format::unknown) {
                gd.color_formats[2] = key.color2;
                gd.color_count = 3;
            }
            if (library.programs()[program].name == "java_gbuffers_water")
                gd.blend.targets[1] = bt;
            gd.depth_format = key.depth;
            gd.name = library.programs()[program].name.c_str();

            if (std::getenv("PERLIN_JAVA_DBG") && !std::strncmp(gd.name, "java_", 5))
                std::fprintf(stderr, "[gpu] pipeline %s colors=%u\n", gd.name, gd.color_count);
            handle = device->create_graphics_pipeline(gd);
            if (handle)
                pipelineNames[handle.value] = gd.name;
        }
        pipelines.emplace(key, handle);
        return lastPipeline = handle;
    }

    void Gpu::ClearPipelines() {
        if (!device)
            return;
        for (auto& [key, handle] : pipelines)
            if (handle)
                device->destroy(handle);
        pipelines.clear();
        pipelineNames.clear();
        lastPipelineValid = false;
        lastPipeline = {};
    }

    bool Gpu::CreateRing(uint32_t slot, uint64_t minimum, bool indexOnly) {
        buffer_desc bd;
        const uint64_t base = indexOnly ? std::min<uint64_t>(settings.ringChunkBytes, 512ull << 10)
                                        : settings.ringChunkBytes;
        const uint64_t extra = indexOnly ? 0 : uniformRangeBytes;
        bd.size = std::max(base, AlignUp(minimum, 65536)) + extra;
        buffer_usage plain = buffer_usage::vertex | buffer_usage::uniform | buffer_usage::copy_src;
        if (!SeparateIndexBuffers())
            plain = plain | buffer_usage::index;
        if (Caps().features.multi_draw_indirect)
            plain = plain | buffer_usage::indirect;
        bd.memory = memory_class::upload;
        bd.name = indexOnly ? "frame index ring" : "frame ring";
        RingChunk ring;
        ring.indexOnly = indexOnly;
        if (indexOnly) {
            bd.usage = buffer_usage::index | buffer_usage::copy_src;
            ring.buffer = device->create_buffer(bd);
        } else {
            if (ringStorage) {
                bd.usage = plain | buffer_usage::storage;
                ring.buffer = device->create_buffer(bd);
                if (!ring.buffer) {
                    ringStorage = false;
                    Log("gpu", "the frame ring cannot be shader storage here: gpu culling of entities is off");
                }
            }
            if (!ring.buffer) {
                bd.usage = plain;
                ring.buffer = device->create_buffer(bd);
            }
        }
        if (!ring.buffer)
            return false;
        ring.data = device->map(ring.buffer);
        if (!ring.data) {
            device->destroy(ring.buffer);
            return false;
        }
        ring.size = bd.size - extra;
        bind_group_handle group{};
        if (!indexOnly) {
            bind_group_entry entry;
            entry.binding = 0;
            entry.buffer = {ring.buffer, 0, uniformRangeBytes};
            bind_group_desc gd;
            gd.layout = uniformLayout;
            gd.entries = std::span<const bind_group_entry>(&entry, 1);
            gd.name = "uniform ring";
            group = device->create_bind_group(gd);
            if (!group) {
                device->destroy(ring.buffer);
                return false;
            }
        }
        rings[slot].push_back(ring);
        // Keep chunk numbers identical in both arrays. Index chunks have no uniform binding.
        ringGroups[slot].push_back(group);
        return true;
    }

    void Gpu::ReleaseRings() {
        for (size_t s = 0; s < rings.size(); s++) {
            for (RingChunk& r : rings[s])
                device->destroy(r.buffer);
            for (bind_group_handle g : ringGroups[s])
                if (g) device->destroy(g);
        }
        rings.clear();
        ringGroups.clear();
        ringCursor.clear();
        indexRingCursor.clear();
        frameOpen = false;
        liveUploadWindow = false;
    }

    RingSlice Gpu::Ring(uint64_t bytes, uint64_t align) {
        return RingImpl(bytes, align, false);
    }

    RingSlice Gpu::IndexRing(uint64_t bytes, uint64_t align) {
        return RingImpl(bytes, align, SeparateIndexBuffers());
    }

    RingSlice Gpu::RingImpl(uint64_t bytes, uint64_t align, bool indexOnly) {
        const uint32_t slot = FrameSlot();
        auto& chunks = rings[slot];
        auto& cursor = indexOnly ? indexRingCursor[slot] : ringCursor[slot];
        for (uint32_t i = cursor; i < chunks.size(); i++) {
            RingChunk& r = chunks[i];
            if (r.indexOnly != indexOnly || r.sealed)
                continue;
            const uint64_t at = AlignUp(r.used, align);
            if (at <= r.size && bytes <= r.size - at) {
                r.used = at + bytes;
                cursor = i;
                return {r.buffer, i, at, r.data + at};
            }
        }
        if (!CreateRing(slot, bytes + align, indexOnly))
            return {};
        RingChunk& r = chunks.back();
        r.used = bytes;
        cursor = static_cast<uint32_t>(chunks.size() - 1);
        return {r.buffer, cursor, 0, r.data};
    }

    void Gpu::FlushRings() {
        frameOpen = false;
        liveUploadWindow = false;
        FlushRingWrites();
    }

    void Gpu::FlushRingWrites() {
        if (rings.empty())
            return;
        for (RingChunk& r : rings[FrameSlot()])
            if (r.used && !r.sealed)
                device->flush(r.buffer, 0, r.used);
    }

    void Gpu::ReclaimUploadMemory() {
        // Keep a warm allocation during sustained streaming; shed one-off spikes
        // after a quiet interval. Never release bytes referenced by pending writes.
        const uint32_t kQuietFrames = pendingBytes.capacity() > (64ull << 20) ? 30 : 120;
        if (pendingBytes.capacity() > (4ull << 20) && pendingPeak <= pendingBytes.capacity() / 4) {
            if (pendingLowFrames < kQuietFrames) ++pendingLowFrames;
            if (pendingLowFrames >= kQuietFrames && pendingBytes.empty()) {
                decltype(pendingBytes)().swap(pendingBytes);
                pendingLowFrames = 0;
            }
        } else {
            pendingLowFrames = 0;
        }
        pendingPeak = pendingBytes.size();
    }

    void Gpu::BeginFrame() {
        device->begin_frame();
        if (device->lost()) {
            const FrameNote& note = LastFrameNote();
            Log("gpu", "the graphics device was lost (driver timeout); last frame {}x{}, safe level {}; next launch uses safer settings",
                note.width.load(), note.height.load(), SafeModeLevel().load());
            if (GpuLostHandler())
                GpuLostHandler()();
            std::exit(3);
        }
        for (const bind_group_handle& g : retiredGroups)
            device->destroy(g);
        retiredGroups.clear();
        const uint32_t slot = FrameSlot();
        ReclaimUploadMemory();
        if (slot < transferSlots.size()) {
            auto& transfer = transferSlots[slot];
            const bool oversized = transfer.size > (2ull << 20) && transfer.used <= transfer.size / 4;
            transfer.lowCycles = transfer.buffer && (!transfer.used || oversized) ? transfer.lowCycles + 1 : 0;
            // begin_frame has waited for every queue that used this slot.
            const uint32_t quietCycles = transfer.size > (16ull << 20) ? 30 : 120;
            if (transfer.buffer && transfer.lowCycles >= quietCycles) {
                device->destroy(transfer.buffer);
                transfer = {};
            }
            transfer.used = 0;
        }
        auto& chunks = rings[slot];
        auto& groups = ringGroups[slot];
        constexpr uint32_t kIdleCycles = 240;
        for (size_t i = chunks.size(); i-- > 0;) {
            RingChunk& r = chunks[i];
            const bool oversized = r.size > 2 * settings.ringChunkBytes;
            // Keep a heavily used large buffer. A startup-sized allocation
            // serving only a small steady-state workload should eventually shrink.
            const bool underused = oversized && r.used <= r.size / 4 && r.used <= settings.ringChunkBytes;
            r.idle = (r.used && !underused) ? 0 : r.idle + 1;
            if (r.idle < kIdleCycles || (i == 0 && !oversized))
                continue;
            device->destroy(r.buffer);
            if (i < groups.size()) {
                if (groups[i]) device->destroy(groups[i]);
                groups.erase(groups.begin() + static_cast<std::ptrdiff_t>(i));
            }
            chunks.erase(chunks.begin() + static_cast<std::ptrdiff_t>(i));
        }
        for (RingChunk& r : chunks) {
            r.used = 0;
            r.sealed = false;
        }
        ringCursor[slot] = 0;
        indexRingCursor[slot] = 0;
        frameOpen = true;
        liveUploadWindow = true;
    }

    void Gpu::EndFrame() {
        // Preserve the dependency chain even if the frame was abandoned
        // after recording cull work but before the frame-start upload flush.
        SubmitDeferredTerrainCompute();
        // A skipped surface frame must not leave uploads pointing into a frame ring that will
        // be recycled on a subsequent begin_frame. Keep those uploads in ordinary CPU staging.
        if (!bufferWrites.empty()) {
            auto& chunks = rings[FrameSlot()];
            for (BufferWrite& write : bufferWrites) {
                if (!write.staged)
                    continue;
                const auto ring = std::find_if(chunks.begin(), chunks.end(), [&](const RingChunk& r) {
                    return r.buffer == write.staged;
                });
                if (ring == chunks.end() || !ring->data || write.source > ring->used ||
                    write.bytes > ring->used - write.source) {
                    Log("gpu", "invalid staging allocation in skipped frame");
                    write.bytes = 0;
                    continue;
                }
                const uint64_t at = AlignUp(pendingBytes.size(), 16);
                pendingBytes.resize(at + write.bytes);
                TrackPendingPeak();
                std::memcpy(&pendingBytes[at], ring->data + write.source, write.bytes);
                write.source = at;
                write.staged = {};
            }
            std::erase_if(bufferWrites, [](const BufferWrite& w) { return w.bytes == 0; });
        }
        if (!imageWrites.empty()) {
            const auto& chunks = rings[FrameSlot()];
            for (auto& w : imageWrites) {
                if (!w.staged) continue;
                const auto ring = std::find_if(chunks.begin(), chunks.end(), [&](const RingChunk& r) {
                    return r.buffer == w.staged;
                });
                const auto* desc = device->get_desc(w.texture);
                if (!desc || ring == chunks.end() || !ring->data || w.source > ring->used || w.ByteSize() > ring->used - w.source) {
                    w.blockRows = 0;
                    continue;
                }
                const uint64_t alignment = std::lcm<uint64_t>(std::max<uint64_t>(16, Caps().limits.copy_offset_alignment),
                    std::max<uint64_t>(1, FormatBytes(desc->format)));
                const uint64_t at = AlignUp(pendingBytes.size(), alignment);
                pendingBytes.resize(at + w.ByteSize());
                TrackPendingPeak();
                std::memcpy(&pendingBytes[at], ring->data + w.source, w.ByteSize());
                w.source = at;
                w.staged = {};
            }
            std::erase_if(imageWrites, [](const ImageWrite& w) { return !w.blockRows; });
        }
        frameOpen = false;
        liveUploadWindow = false;
        device->end_frame();
#ifdef __EMSCRIPTEN__
        if (settings.api == api::webgpu) perlin_web_gpu_submit_frame();
#endif
    }

    void Gpu::RefreshSurfaceExtent() {
        if (!swapchain)
            return;
        targetFormat = swapchain->get_format();
        if (swapchain->width() && swapchain->height()) {
            targetWidth = swapchain->width();
            targetHeight = swapchain->height();
        }
    }

    bool Gpu::AcquireImage(swapchain::image& out) {
        if (offscreen) {
            out.texture = offscreen;
            out.index = 0;
            return true;
        }
        const bool ok = swapchain && swapchain->acquire(out) && out.texture;
        surfaceResize.Acquired(ok, settings.api == api::vulkan || settings.api == api::webgpu);
        if (!ok)
            return false;
        if (settings.api == api::webgpu) webGpuSurfaceImage = out.texture;
        RefreshSurfaceExtent();
        // Some backends recreate inside acquire(). The acquired image is the final authority.
        if (const texture_desc* td = device->get_desc(out.texture); td && td->width && td->height) {
            targetWidth = td->width;
            targetHeight = td->height;
            targetFormat = td->format;
        }
        return true;
    }

    void Gpu::PresentImage() {
        if (swapchain && !offscreen) {
            swapchain->present();
#ifdef __EMSCRIPTEN__
            perlin_web_frame_presented();
#endif
        }
    }

    bool Gpu::SetExportTarget(bool enabled, uint32_t w, uint32_t h) {
        if (!device || frameOpen)
            return false;
        if (settings.offscreen)
            return static_cast<bool>(offscreen);
        if (!enabled) {
            if (offscreen) {
                device->wait_idle();
                DestroyTexture(offscreen);
                offscreen = {};
                RefreshSurfaceExtent();
                surfaceResize.RequireRecreate();
            }
            return false;
        }
        if (offscreen)
            return true;
        if (!w || !h)
            return false;
        // Keep the native swapchain untouched; the export can use arbitrary
        // output sizes without a compositor, refresh-rate or window-size limit.
        texture_desc td;
        td.format = format::rgba8_unorm;
        td.width = w;
        td.height = h;
        td.usage = texture_usage::color_target | texture_usage::copy_src | texture_usage::sampled;
        td.name = "replay export target";
        const auto next = device->create_texture(td);
        if (!next)
            return false;
        device->wait_idle();
        offscreen = next;
        targetFormat = td.format;
        targetWidth = w;
        targetHeight = h;
        return true;
    }

    bool Gpu::PrepareSurface(uint32_t w, uint32_t h, bool drawable, bool nativeChanged) {
        const SurfaceExtent desired{w, h};
        if (offscreen) {
            if (!desired.Valid())
                return false;
            if (w == targetWidth && h == targetHeight) {
                surfaceResize.Complete(desired, true);
                return true;
            }
            if (settings.api != api::webgpu) device->wait_idle();
            texture_desc td;
            td.format = targetFormat;
            td.width = w;
            td.height = h;
            td.usage = texture_usage::color_target | texture_usage::copy_src | texture_usage::sampled;
            td.name = "offscreen target";
            const texture_handle next = device->create_texture(td);
            if (!next) {
                surfaceResize.Complete(desired, false);
                return false;
            }
            DestroyTexture(offscreen);
            offscreen = next;
            targetWidth = w;
            targetHeight = h;
            surfaceResize.Complete(desired, true);
            return true;
        }
#ifdef __EMSCRIPTEN__
        if (drawable && desired.Valid() && !BrowserCanvasMatches(w, h, settings.api)) {
            // Retry on the next animation frame; never render against a stale
            // default framebuffer or overwrite its newly resized contents.
            surfaceResize.Complete(desired, false);
            return false;
        }
#endif
#ifdef __EMSCRIPTEN__
        if (swapchain && surfaceResize.ReadyFor(desired) &&
            (swapchain->width() != w || swapchain->height() != h))
            surfaceResize.RequireRecreate();
#endif
        const bool vulkan = settings.api == api::vulkan;
        const auto action = surfaceResize.Plan(desired, drawable, static_cast<bool>(swapchain),
                                               nativeChanged, vulkan || settings.api == api::webgpu);
        switch (action) {
        case SurfaceResizeState::Action::Suspend:
            return false;
        case SurfaceResizeState::Action::Keep:
            RefreshSurfaceExtent();
            return true;
        case SurfaceResizeState::Action::Recreate:
            return RecreateSurface(w, h);
        case SurfaceResizeState::Action::Resize:
            break;
        }
        // Do not resize an in-flight Vulkan swapchain. This runs before begin_frame().
        if (vulkan)
            device->wait_idle();
        bool ok = swapchain->resize(w, h) && swapchain->width() && swapchain->height();
#ifdef __EMSCRIPTEN__
        if (ok) ok = swapchain->width() == w && swapchain->height() == h && BrowserCanvasMatches(w, h, settings.api);
#endif
        surfaceResize.Complete(desired, ok);
        if (ok) {
            RefreshSurfaceExtent();
            Log("display", "swapchain requested {}x{}, actual {}x{}", w, h, targetWidth, targetHeight);
        } else
            Log("render", "swapchain resize to {}x{} failed; retrying before the next frame", w, h);
        return ok;
    }

    bool Gpu::RecreateSurface(uint32_t w, uint32_t h) {
        if (offscreen || w == 0 || h == 0)
            return false;
        if (settings.api != api::webgpu) device->wait_idle();
        if (webGpuSurfaceImage) {
            ForgetTexture(webGpuSurfaceImage);
            webGpuSurfaceImage = {};
        }
        // Keep the native HWND alive while retiring the old swapchain. In particular, do not
        // destroy a Win32 child surface while the Vulkan presentation engine is using it.
        swapchain.reset();
        swapchainLifetime.reset();
        swapchain_desc sc;
        sc.window = settings.window;
        sc.width = w;
        sc.height = h;
        sc.image_count = std::max(2u, settings.framesInFlight + 1);
        sc.present = settings.present;
        sc.hdr = settings.hdr;
        sc.allow_sampling = true;
        swapchainLifetime = settings.windowLifetime;
        swapchain = device->create_swapchain(sc);
        bool ok = swapchain && swapchain->width() && swapchain->height();
#ifdef __EMSCRIPTEN__
        if (ok) ok = swapchain->width() == w && swapchain->height() == h && BrowserCanvasMatches(w, h, settings.api);
#endif
        surfaceResize.Complete({w, h}, ok);
        if (ok) {
            RefreshSurfaceExtent();
            Log("display", "swapchain requested {}x{}, actual {}x{}", w, h, targetWidth, targetHeight);
        }
        Log("render", "swapchain recreation {}x{}: {}", w, h, ok ? "ok" : "failed");
        return ok;
    }

    void Gpu::SetPresentMode(present_mode mode) {
        if (settings.present == mode)
            return;
        settings.present = mode;
        if (settings.api == api::vulkan) {
            // A present-mode change is another swapchain change. Defer it to PrepareSurface.
            surfaceResize.RequireRecreate();
        } else if (swapchain) {
            swapchain->set_present_mode(mode);
        }
    }

    bind_group_handle Gpu::TextureGroup(const TextureSet& set) {
        if (const auto recent = recentTextureGroups.Find(set))
            return recent;
        const auto remember = [&](bind_group_handle group) {
            recentTextureGroups.Remember(set, group);
            return group;
        };
        if (const auto it = textureGroups.find(set); it != textureGroups.end()) return remember(it->second);
        auto& entries = textureEntryScratch;
        entries.clear();
        entries.reserve(library.texture_slots().size() * 2);
        if (set.indexedAtlas) {
            if (!indexedTextureLayout || !indexedAtlasTable) return {};
            std::array<texture_handle, 4> pages{};
            for (size_t i = 0; i < pages.size(); ++i) pages[i] = set.texture[kAtlasSlots[i]];
            if (!indexedAtlasTable->Append(*device, pages, entries)) return {};
        }
        for (const texture_slot& slot : library.texture_slots()) {
            if (set.indexedAtlas && IsAtlasSlot(slot.slot)) {
                if (slot.slot == 0) {
                    bind_group_entry s{};
                    s.binding = 1;
                    s.sampler = samplers[static_cast<size_t>(set.sampler[0])];
                    entries.push_back(s);
                }
                continue;
            }
            texture_handle tex = set.texture[slot.slot];
            if (!tex)
                tex = slot.array ? whiteArray : white2d;
            bind_group_entry t;
            t.binding = slot.slot * 2;
            t.texture.texture = tex;
            t.texture.view_dim = slot.array ? texture_dim::tex2d_array : texture_dim::tex2d;
            entries.push_back(t);
            bind_group_entry s;
            s.binding = slot.slot * 2 + 1;
            s.sampler = samplers[static_cast<size_t>(set.sampler[slot.slot])];
            entries.push_back(s);
        }
        bind_group_desc gd;
        gd.layout = set.indexedAtlas ? indexedTextureLayout : textureLayout;
        gd.entries = entries;
        gd.name = "textures";
        const bind_group_handle group = device->create_bind_group(gd);
        if (group) {
            textureGroups.emplace(set, group);
            remember(group);
        }
        return group;
    }

    bool Gpu::RecordArenaCopies(command_list& list, buffer_handle src, std::span<const ArenaCopy> copies) {
        if (!src || copies.empty() || !frameOpen || liveUploadWindow || list.queue() != queue_type::graphics ||
            (Api() != api::vulkan && Api() != api::d3d12)) return false;
        const auto* source = device->get_desc(src);
        const auto sourceState = bufferStates.find(src.value);
        if (!source || !has(source->usage, buffer_usage::copy_src) || sourceState == bufferStates.end() ||
            sourceState->second != state::vertex_buffer) return false;
        const uint64_t sourceBytes = source->size;
        std::unordered_set<uint32_t> destinations;
        std::vector<buffer_barrier> before{{src, state::vertex_buffer, state::copy_src}};
        std::vector<buffer_barrier> after{{src, state::copy_src, state::vertex_buffer}};
        for (const auto& c : copies) {
            if (!c.dst || c.dst == src || !c.bytes || ((c.bytes | c.dstOffset | c.srcOffset) & 3u) ||
                c.srcOffset > sourceBytes || c.bytes > sourceBytes - c.srcOffset) return false;
            const auto* dest = device->get_desc(c.dst);
            const auto known = bufferStates.find(c.dst.value);
            if (!dest || !has(dest->usage, buffer_usage::copy_dst) || known == bufferStates.end() ||
                known->second != state::vertex_buffer || c.dstOffset > dest->size ||
                c.bytes > dest->size - c.dstOffset) return false;
            if (destinations.insert(c.dst.value).second) {
                before.push_back({c.dst, state::vertex_buffer, state::copy_dst});
                after.push_back({c.dst, state::copy_dst, state::vertex_buffer});
            }
        }
        // A later pending upload must never overwrite the source or reserved
        // destination after its logical address has been changed.
        for (const auto& w : bufferWrites)
            if (w.buffer == src || destinations.contains(w.buffer.value)) return false;
        list.barrier({}, before);
        submission::CopyRange pending{};
        for (const auto& c : copies) {
            const submission::CopyRange next{c.dst, src, c.dstOffset, c.srcOffset, c.bytes};
            if (!submission::MergeCopy(pending, next)) {
                if (pending.bytes) list.copy_buffer(pending.dst, pending.dstOffset, pending.src, pending.srcOffset, pending.bytes);
                pending = next;
            }
        }
        if (pending.bytes) list.copy_buffer(pending.dst, pending.dstOffset, pending.src, pending.srcOffset, pending.bytes);
        list.barrier({}, after);
        return true;
    }

    void Gpu::MarkFreshBuffer(buffer_handle buffer) {
        if (settings.asyncFreshUploads && buffer && !bufferStates.contains(buffer.value))
            freshBuffers.insert(buffer.value);
    }

    void Gpu::ForgetBuffer(buffer_handle buffer) {
        freshBuffers.erase(buffer.value);
        bufferStates.erase(buffer.value);
        std::erase_if(bufferWrites, [&](const BufferWrite& w) { return w.buffer == buffer; });
    }

    void Gpu::ForgetTexture(texture_handle texture) {
        if (texture) ++textureLifetimeEpoch;
        recentTextureGroups.ForgetIf([&](const TextureSet& set) {
            return std::ranges::find(set.texture, texture) != set.texture.end();
        });
        for (auto it = textureGroups.begin(); it != textureGroups.end();) {
            bool uses = false;
            for (const texture_handle& t : it->first.texture)
                uses |= t == texture;
            if (uses) {
                retiredGroups.push_back(it->second);
                it = textureGroups.erase(it);
            } else {
                ++it;
            }
        }
        textureStates.erase(texture.value);
    }

    texture_handle Gpu::CreateSampled(texture_desc desc) {
        desc.usage = desc.usage | texture_usage::sampled | texture_usage::copy_dst | texture_usage::copy_src;
        const texture_handle h = device->create_texture(desc);
        if (h)
            textureStates[h.value] = state::undefined;
        return h;
    }

    void Gpu::DestroyTexture(texture_handle texture) {
        if (!texture || !device)
            return;

        imageWrites.erase(std::remove_if(imageWrites.begin(), imageWrites.end(),
                                         [&](const ImageWrite& w) { return w.texture == texture; }),
                          imageWrites.end());
        std::erase_if(scatterWrites, [&](const ScatterWrite& w) { return w.texture == texture.value; });
        ForgetTexture(texture);
        device->destroy(texture);
    }

    void Gpu::WriteBuffer(buffer_handle buffer, state resting, uint64_t byteOffset, const void* data,
                          uint64_t bytes) {
        if (void* out = StageBuffer(buffer, resting, byteOffset, bytes))
            std::memcpy(out, data, bytes);
    }

    void* Gpu::StageBuffer(buffer_handle buffer, state resting, uint64_t byteOffset, uint64_t bytes) {
        if (!bytes || !buffer)
            return nullptr;
        // Keep fresh copy-queue uploads in ordinary CPU memory. Reading mapped
        // write-combined graphics upload memory back on the CPU can be very slow.
        bool mayTransferLive = false;
        if (settings.asyncLiveUploads && liveUploadWindow && TransferReadState(resting)) {
            const auto known = bufferStates.find(buffer.value);
            mayTransferLive = known != bufferStates.end() && TransferReadState(known->second);
            if (mayTransferLive) {
                const auto* desc = device->get_desc(buffer);
                mayTransferLive = desc && desc->memory == memory_class::gpu_only && !desc->cross_queue &&
                    has(desc->usage, buffer_usage::copy_dst);
            }
        }
        if (frameOpen && bytes >= (16u << 10) && FrameSlot() < rings.size() &&
            !freshBuffers.contains(buffer.value) && !mayTransferLive) {
            const RingSlice slice = Ring(bytes, std::max<uint64_t>(256, Caps().limits.copy_offset_alignment));
            if (slice.data) {
                bufferWrites.push_back({buffer, resting, byteOffset, bytes, slice.offset, slice.buffer});
                return slice.data;
            }
        }
        const uint64_t at = AlignUp(pendingBytes.size(), 16);
        pendingBytes.resize(at + bytes);
        TrackPendingPeak();
        bufferWrites.push_back({buffer, resting, byteOffset, bytes, at});
        return &pendingBytes[at];
    }

    buffer_handle Gpu::CreateStatic(const void* data, uint64_t bytes, buffer_usage usage, const char* name) {
        buffer_desc bd;
        bd.size = AlignUp(bytes, 4);
        bd.usage = usage | buffer_usage::copy_dst;
        bd.memory = memory_class::gpu_only;
        bd.name = name;
        const buffer_handle h = device->create_buffer(bd);
        MarkFreshBuffer(h);
        WriteBuffer(h, has(usage, buffer_usage::index) ? state::index_buffer : state::vertex_buffer, 0, data,
                    bytes);
        return h;
    }

    void Gpu::WriteTexture(texture_handle texture, uint32_t layer, uint32_t x, uint32_t y, uint32_t width,
                           uint32_t height, const void* data, uint32_t rowBytes, uint32_t mip) {
        // A copy must land after the scatter writes queued before it.
        if (!scatterWrites.empty())
            DemoteScatter(texture.value);
        const texture_desc* td = device->get_desc(texture);
        if (!td || !data || mip >= td->mips || mip >= 32 || layer >= TextureSlices(*td, mip) || td->samples != 1)
            return;
        const auto fi = get_format_info(td->format);
        const uint32_t mw = std::max(1u, td->width >> mip), mh = std::max(1u, td->height >> mip);
        if (!fi.bytes_per_block || !fi.block_width || !fi.block_height ||
            !AlignedRegion(x, width, mw, fi.block_width) || !AlignedRegion(y, height, mh, fi.block_height)) return;
        const uint64_t packed = ((uint64_t{width} + fi.block_width - 1) / fi.block_width) * fi.bytes_per_block;
        const uint64_t srcPitch = rowBytes ? rowBytes : packed;
        const uint64_t pitch64 = AlignUp(packed, std::lcm<uint64_t>(std::max(1u, Caps().limits.copy_row_pitch_alignment), fi.bytes_per_block));
        if (srcPitch < packed || pitch64 > UINT32_MAX) return;
        const uint32_t pitch = static_cast<uint32_t>(pitch64);
        const uint32_t blockRows = (height - 1) / fi.block_height + 1;
        const uint32_t stripRows = std::max<uint32_t>(1, static_cast<uint32_t>((16ull << 20) / pitch));
        const uint64_t alignment = std::lcm<uint64_t>(std::max<uint64_t>(16, Caps().limits.copy_offset_alignment), fi.bytes_per_block);
        // Graphics-only uploads need not make a second CPU copy. Preserve CPU
        // staging for potential dedicated-queue work (do not read back WC memory).
        const bool mayAsync = settings.asyncLiveUploads && liveUploadWindow && !td->cross_queue &&
            has(td->usage, texture_usage::sampled) && !has(td->usage, texture_usage::storage) &&
            !has(td->usage, texture_usage::color_target) && !has(td->usage, texture_usage::depth_target);
        for (uint32_t first = 0; first < blockRows;) {
            const uint32_t rows = std::min(stripRows, blockRows - first);
            const uint64_t bytes = uint64_t{pitch} * rows;
            uint64_t at = 0;
            buffer_handle staged{};
            uint8_t* dest = nullptr;
            if (frameOpen && !mayAsync && bytes >= (16u << 10)) {
                const auto slice = Ring(bytes, alignment);
                if (slice.data) { staged = slice.buffer; at = slice.offset; dest = slice.data; }
            }
            if (!dest) {
                at = AlignUp(pendingBytes.size(), alignment);
                if (bytes > pendingBytes.max_size() - std::min<uint64_t>(at, pendingBytes.max_size())) return;
                pendingBytes.resize(at + bytes);
                TrackPendingPeak();
                dest = reinterpret_cast<uint8_t*>(pendingBytes.data()) + at;
            }
            const auto* src = static_cast<const uint8_t*>(data) + uint64_t{first} * srcPitch;
            if (srcPitch == pitch && packed == pitch) std::memcpy(dest, src, bytes);
            else for (uint32_t row = 0; row < rows; ++row)
                std::memcpy(dest + uint64_t{row} * pitch, src + uint64_t{row} * srcPitch, packed);
            const uint32_t firstY = first * fi.block_height;
            const uint32_t texelRows = static_cast<uint32_t>(std::min<uint64_t>(height - firstY, uint64_t{rows} * fi.block_height));
            imageWrites.push_back({texture, mip, layer, x, y + firstY, width, texelRows, at, pitch, rows, staged});
            first += rows;
        }
    }

    state Gpu::StateOf(texture_handle texture) const {
        const auto it = textureStates.find(texture.value);
        return it == textureStates.end() ? state::undefined : it->second;
    }

    void Gpu::SetState(texture_handle texture, conduit::state state) {
        textureStates[texture.value] = state;
    }

    void Gpu::Transition(command_list& list, texture_handle texture, state to) {
        const state from = StateOf(texture);
        if (from == to)
            return;
        texture_barrier b;
        b.texture = texture;
        b.before = from;
        b.after = to;
        list.barrier(b);
        textureStates[texture.value] = to;
    }

    void Gpu::TransitionBatch(command_list& list, std::span<const TextureTransition> transitions) {
        std::array<texture_barrier, 64> barriers{};
        size_t count = 0;
        const auto flush = [&] {
            if (count) list.barrier(std::span<const texture_barrier>(barriers.data(), count), {});
            count = 0;
        };
        for (const auto& t : transitions) {
            if (!t.texture) continue;
            const auto it = textureStates.try_emplace(t.texture.value, state::undefined).first;
            const state from = it->second;
            if (from == t.to && !t.force) continue;
            if (count == barriers.size() || std::any_of(barriers.begin(), barriers.begin() + count,
                [&](const texture_barrier& b) { return b.texture == t.texture; })) flush();
            texture_barrier b{};
            b.texture = t.texture; b.before = from; b.after = t.to;
            barriers[count++] = b;
            it->second = t.to;
        }
        flush();
    }

    void Gpu::PlanTransitions(std::span<const TextureTransition> transitions, std::vector<texture_barrier>& barriers) {
        barriers.clear();
        for (const auto& t : transitions) {
            if (!t.texture) continue;
            auto it = textureStates.try_emplace(t.texture.value, state::undefined).first;
            if (it->second == t.to && !t.force) continue;
            texture_barrier b{};
            b.texture = t.texture; b.before = it->second; b.after = t.to;
            barriers.push_back(b);
            it->second = t.to;
        }
    }

    // Exclusive staging storage is separate from the graphics ring: queue ownership
    // never changes for a mapped upload buffer used by both graphics and copy.
    // Only explicitly marked, never-used destinations may enter this path.
    void Gpu::FlushFreshUploads(command_list& list, fence_op* deferred) {
        if (!frameOpen || freshBuffers.empty() || !transferFence || list.queue() != queue_type::graphics ||
            FrameSlot() >= transferSlots.size() || transferValue == UINT64_MAX)
            return;
        constexpr uint64_t kMinBytes = 256ull << 10, kMaxBytes = 64ull << 20;
        const uint64_t limit = std::min(kMaxBytes, Caps().limits.max_buffer_size);
        auto& slot = transferSlots[FrameSlot()];
        struct Copy {
            const BufferWrite* write;
            const uint8_t* data;
            uint64_t source;
        };
        struct Group {
            buffer_barrier before, after;
            size_t first, end;
        };
        static thread_local std::vector<const BufferWrite*> order;
        static thread_local std::vector<Copy> copies;
        static thread_local std::vector<Group> groups;
        order.clear(); copies.clear(); groups.clear();
        // Even before rejecting invalid/overlapping groups, this is an upper
        // bound on transferable bytes. Below the threshold there is no reason
        // to sort writes or build a dedicated copy-queue submission.
        uint64_t candidateBytes = 0;
        for (const auto& w : bufferWrites) {
            if (!freshBuffers.contains(w.buffer.value)) continue;
            order.push_back(&w);
            candidateBytes += std::min(kMinBytes - candidateBytes, w.bytes);
        }
        if (candidateBytes < kMinBytes || limit < kMinBytes) return;
        const auto less = [](const auto* a, const auto* b) {
            return a->buffer.value < b->buffer.value || (a->buffer == b->buffer && a->offset < b->offset);
        };
        if (!std::is_sorted(order.begin(), order.end(), less))
            std::sort(order.begin(), order.end(), less);
        const auto& chunks = rings[FrameSlot()];
        uint64_t bytes = 0;
        for (size_t first = 0; first < order.size();) {
            size_t end = first + 1;
            const auto& w0 = *order[first];
            while (end < order.size() && order[end]->buffer == w0.buffer) ++end;
            const buffer_desc* desc = device->get_desc(w0.buffer);
            const size_t beginCopies = copies.size();
            const uint64_t beginBytes = bytes;
            bool valid = desc && desc->memory == memory_class::gpu_only && !desc->cross_queue &&
                has(desc->usage, buffer_usage::copy_dst) && !bufferStates.contains(w0.buffer.value) &&
                (w0.state == state::vertex_buffer || w0.state == state::index_buffer);
            uint64_t previousEnd = 0;
            for (size_t i = first; valid && i < end; ++i) {
                const auto& w = *order[i];
                if (!w.bytes || ((w.bytes | w.offset) & 3) || w.state != w0.state ||
                    w.offset < previousEnd || w.offset > desc->size || w.bytes > desc->size - w.offset ||
                    bytes > limit || w.bytes > limit - bytes) { valid = false; break; }
                const uint8_t* data = nullptr;
                if (w.staged) {
                    const auto ring = std::find_if(chunks.begin(), chunks.end(), [&](const RingChunk& r) {
                        return r.buffer == w.staged;
                    });
                    if (ring != chunks.end() && ring->data && w.source <= ring->used && w.bytes <= ring->used - w.source)
                        data = ring->data + w.source;
                } else if (w.source <= pendingBytes.size() && w.bytes <= pendingBytes.size() - w.source) {
                    data = reinterpret_cast<const uint8_t*>(pendingBytes.data()) + w.source;
                }
                if (!data) { valid = false; break; }
                copies.push_back({&w, data, bytes});
                bytes += w.bytes;
                previousEnd = w.offset + w.bytes;
            }
            if (valid) {
                groups.push_back({{w0.buffer, state::undefined, state::copy_dst, queue_type::copy, queue_type::copy},
                                  {w0.buffer, state::copy_dst, w0.state, queue_type::copy, queue_type::graphics},
                                  beginCopies, copies.size()});
            } else {
                copies.resize(beginCopies);
                bytes = beginBytes;
            }
            first = end;
        }
        if (bytes < kMinBytes || slot.used > limit || bytes > limit - slot.used) return;
        const uint64_t needed = slot.used + bytes;
        if (needed > slot.size) {
            // A previous submission may still be reading this slot. Never replace it mid-frame.
            if (slot.used) return;
            buffer_desc bd;
            bd.size = std::min(limit, std::max<uint64_t>(2ull << 20, AlignUp(needed, 1ull << 20)));
            bd.usage = buffer_usage::copy_src;
            bd.memory = memory_class::upload;
            bd.name = "exclusive copy queue staging";
            const auto h = device->create_buffer(bd);
            if (!h) return;
            uint8_t* data = device->map(h);
            if (!data) { device->destroy(h); return; }
            if (slot.buffer) device->destroy(slot.buffer);
            slot = {h, data, bd.size, 0};
        }
        // Reserve acquisition before submission: allocation failure cannot leave resources owned by copy.
        auto* acquire = deferred ? &list : device->acquire_command_list(queue_type::graphics);
        if (!acquire) return;
        for (auto& c : copies) {
            c.source += slot.used;
            std::memcpy(slot.data + c.source, c.data, c.write->bytes);
        }
        device->flush(slot.buffer, slot.used, bytes);
        static thread_local std::vector<buffer_barrier> before, after;
        before.clear(); after.clear();
        for (const auto& g : groups) { before.push_back(g.before); after.push_back(g.after); }
        struct Task {
            std::span<const buffer_barrier> before, after;
            std::span<const Copy> copies;
            buffer_handle source;
        };
        const auto recordGroup = [](command_list& cmd, void* context) noexcept {
            const auto& task = *static_cast<const Task*>(context);
            cmd.barrier({}, task.before);
            submission::CopyRange merged{};
            const auto emit = [&] {
                if (merged.bytes) cmd.copy_buffer(merged.dst, merged.dstOffset, merged.src, merged.srcOffset, merged.bytes);
            };
            for (const auto& c : task.copies) {
                const submission::CopyRange next{c.write->buffer, task.source, c.write->offset, c.source, c.write->bytes};
                if (!submission::MergeCopy(merged, next)) { emit(); merged = next; }
            }
            emit();
            cmd.barrier({}, task.after);
        };
        std::span<command_list* const> lists;
        command_list* serial = nullptr;
        // DX12 tracks resource states at recording time. Keep that path serial.
        // Vulkan lists touch disjoint destinations and only read the shared staging allocation.
        if (settings.parallelUploads && (Api() == api::vulkan || Api() == api::none) && groups.size() >= 4 && copies.size() >= 32) {
            if (!uploadRecorder) uploadRecorder = std::make_unique<parallel_recorder>(3);
            // Three workers plus the caller; bound both native command-pool
            // high-water memory and the number of submitted command lists.
            std::array<submission::WorkRange, 4> ranges{};
            std::array<Task, 4> tasks{};
            std::array<recording_job, 4> jobs{};
            const auto count = submission::PartitionGroups(std::span<const Group>(groups), ranges);
            for (size_t i = 0; i < count; ++i) {
                const auto range = ranges[i];
                const size_t first = groups[range.first].first;
                const size_t end = groups[range.end - 1].end;
                tasks[i] = {std::span<const buffer_barrier>(before).subspan(range.first, range.end - range.first),
                    std::span<const buffer_barrier>(after).subspan(range.first, range.end - range.first),
                    std::span<const Copy>(copies).subspan(first, end - first), slot.buffer};
                jobs[i] = {recordGroup, &tasks[i]};
            }
            lists = uploadRecorder->record(*device, queue_type::copy, std::span(jobs).first(count), true);
            if (std::ranges::any_of(lists, [](auto* cmd) { return cmd == nullptr; })) lists = {};
        }
        if (lists.empty()) {
            serial = device->acquire_command_list(queue_type::copy);
            if (!serial) return;
            serial->barrier({}, before);
            submission::CopyRange merged{};
            const auto emit = [&] {
                if (merged.bytes) serial->copy_buffer(merged.dst, merged.dstOffset, merged.src, merged.srcOffset, merged.bytes);
            };
            for (const auto& c : copies) {
                const submission::CopyRange next{c.write->buffer, slot.buffer, c.write->offset, c.source, c.write->bytes};
                if (!submission::MergeCopy(merged, next)) { emit(); merged = next; }
            }
            emit();
            serial->barrier({}, after);
            lists = std::span<command_list* const>(&serial, 1);
        }
        acquire->barrier({}, after);
        const fence_op completion{transferFence, ++transferValue};
        device->submit(queue_type::copy, submit_desc{lists, {}, std::span(&completion, 1), false});
        if (deferred) *deferred = completion;
        else device->submit(queue_type::graphics, submit_desc{std::span<command_list* const>(&acquire, 1), std::span(&completion, 1), {}, false});
        slot.used = needed;
        for (const auto& g : groups) bufferStates[g.after.buffer.value] = g.after.after;
        std::erase_if(bufferWrites, [&](const BufferWrite& w) {
            const auto it = std::lower_bound(groups.begin(), groups.end(), w.buffer.value,
                [](const Group& g, uint32_t id) { return g.after.buffer.value < id; });
            return it != groups.end() && it->after.buffer == w.buffer;
        });
    }

    command_list* Gpu::AcquireTerrainCompute(std::span<const buffer_handle> resources, uint32_t workItems) {
        if (!settings.asyncTerrainCompute || !frameOpen || !liveUploadWindow ||
            deferredTerrainCompute || !computeChain.ready() || workItems < 4096 || resources.empty()) return nullptr;
        for (const auto resource : resources) {
            const auto* desc = device->get_desc(resource);
            if (!desc || !desc->cross_queue) return nullptr;
        }
        // If any cull inputs are being modified this frame, the normal graphics
        // dispatch must follow those uploads. No speculative reads or stale data.
        for (const auto& write : bufferWrites)
            if (std::find(resources.begin(), resources.end(), write.buffer) != resources.end()) return nullptr;
        return device->acquire_command_list(queue_type::compute);
    }

    bool Gpu::SubmitTerrainCompute(command_list& list) {
        if (deferredTerrainCompute || !computeChain.ready() || list.queue() != queue_type::compute)
            return false;
        // On a shared native copy/compute lane, an early compute wait on
        // previous graphics would stall independent fresh copies behind it.
        // Record now (inputs are checked before any flush), but let the
        // upload scheduler place the compute submit at the right boundary.
        if (liveUploadWindow && settings.asyncFreshUploads && pendingBytes.size() >= kMinAsyncBytes &&
            !Caps().features.independent_copy_compute) {
            deferredTerrainCompute = &list;
            return true;
        }
        return computeChain.submit_compute(list);
    }

    void Gpu::SubmitDeferredTerrainCompute() {
        if (!deferredTerrainCompute) return;
        auto* list = deferredTerrainCompute;
        deferredTerrainCompute = nullptr;
        if (!computeChain.submit_compute(*list))
            Log("gpu", "could not submit deferred terrain compute");
    }

    void Gpu::SubmitFrameGraphics(command_list& list, fence_op copy) {
        command_list* cmd = &list;
        SubmitFrameGraphics(std::span<command_list* const>(&cmd, 1), copy);
    }

    void Gpu::SubmitFrameGraphics(std::span<command_list* const> lists, fence_op copy) {
        SubmitDeferredTerrainCompute();
        computeChain.submit_graphics(*device, lists, copy);
    }

    bool Gpu::SubmitIndependentGraphics(std::span<command_list* const> lists, fence_op copy) {
        if (!computeChain.pending() || lists.empty()) return false;
        FlushRingWrites();
        if (!computeChain.submit_independent_graphics(*device, lists, copy)) return false;
        // Later overlay/mod allocations must not dirty mapped noncoherent memory
        // being read by the submitted prefix. Seal used chunks until slot reuse.
        for (auto& chunk : rings[FrameSlot()])
            if (chunk.used) chunk.sealed = true;
        return true;
    }

    bool Gpu::SubmitTerrainReleaseGraphics(std::span<command_list* const> lists, fence_op copy) {
        if (!computeChain.enabled() || lists.empty()) return false;
        SubmitDeferredTerrainCompute();
        FlushRingWrites();
        if (!computeChain.submit_graphics_release(*device, lists, copy)) return false;
        for (auto& chunk : rings[FrameSlot()])
            if (chunk.used) chunk.sealed = true;
        return true;
    }

    std::span<command_list* const> Gpu::RecordGraphicsJobs(std::span<const recording_job> jobs) {
        if (!settings.parallelSceneRecording || jobs.size() < 2) return {};
        if (!uploadRecorder) uploadRecorder = std::make_unique<parallel_recorder>(3);
        return uploadRecorder->record(*device, queue_type::graphics, jobs, true);
    }

    void Gpu::FlushAtFrameStart(command_list& list, fence_op* completion) {
        // Only the frame-start path may record deferred acquisition into the
        // caller's list. Other flush callers still submit their own acquire list.
        fence_op* deferred = liveUploadWindow ? completion : nullptr;
        FlushLiveUploads(list, deferred);
        FlushImpl(list, deferred);
        SubmitDeferredTerrainCompute();
    }

    void Gpu::FlushLiveUploads(command_list& list, fence_op* deferred) {
        if (!settings.asyncLiveUploads || !frameOpen || !liveUploadWindow || !transferFence || list.queue() != queue_type::graphics ||
            !transferReleaseFence || FrameSlot() >= transferSlots.size() || transferValue > UINT64_MAX - 2 ||
            transferReleaseValue == UINT64_MAX || pendingBytes.size() < kMinAsyncBytes)
            return;
        auto& slot = transferSlots[FrameSlot()];
        const uint64_t limit = std::min<uint64_t>(64ull << 20, Caps().limits.max_buffer_size);
        if (slot.used > limit) return;
        const uint64_t start = slot.used;
        uint64_t next = start;
        const uint64_t alignment = std::max<uint64_t>(4, Caps().limits.copy_offset_alignment);
        struct BufferCopy { const BufferWrite* write; uint64_t at; bool live; };
        struct ImageCopy { const ImageWrite* write; uint64_t at; bool live; };
        static thread_local std::vector<const BufferWrite*> bOrder;
        static thread_local std::vector<const ImageWrite*> iOrder;
        static thread_local std::vector<BufferCopy> bCopies;
        static thread_local std::vector<ImageCopy> iCopies;
        static thread_local std::vector<buffer_barrier> bRelease, bBefore, bAfter;
        static thread_local std::vector<texture_barrier> iRelease, iBefore, iAfter;
        bOrder.clear(); iOrder.clear(); bCopies.clear(); iCopies.clear();
        bRelease.clear(); bBefore.clear(); bAfter.clear(); iRelease.clear(); iBefore.clear(); iAfter.clear();
        // Migrate an entire resource or keep all its writes on graphics.
        for (const auto& w : bufferWrites) bOrder.push_back(&w);
        const auto bufferOrder = [](const BufferWrite* a, const BufferWrite* b) {
            return a->buffer.value < b->buffer.value || (a->buffer == b->buffer && a->offset < b->offset);
        };
        if (!std::is_sorted(bOrder.begin(), bOrder.end(), bufferOrder))
            std::sort(bOrder.begin(), bOrder.end(), bufferOrder);
        const auto reserve = [&](uint64_t bytes, uint64_t align, uint64_t& at) {
            at = AlignUp(next, align);
            if (at > limit || bytes > limit - at) return false;
            next = at + bytes;
            return true;
        };
        for (size_t first = 0; first < bOrder.size();) {
            size_t end = first + 1;
            const auto& w = *bOrder[first];
            while (end < bOrder.size() && bOrder[end]->buffer == w.buffer) ++end;
            const auto known = bufferStates.find(w.buffer.value);
            const bool live = known != bufferStates.end();
            const auto before = live ? known->second : state::undefined;
            const auto* desc = device->get_desc(w.buffer);
            bool valid = desc && !desc->cross_queue && desc->memory == memory_class::gpu_only &&
                has(desc->usage, buffer_usage::copy_dst) && TransferReadState(w.state) &&
                (live ? TransferReadState(before) : freshBuffers.contains(w.buffer.value));
            const auto saved = next;
            const auto savedCopies = bCopies.size();
            uint64_t previousEnd = 0;
            for (size_t i = first; valid && i < end; ++i) {
                const auto& x = *bOrder[i];
                uint64_t at = 0;
                if (x.staged || !x.bytes || ((x.offset | x.bytes) & 3) || x.state != w.state ||
                    x.offset < previousEnd || x.offset > desc->size || x.bytes > desc->size - x.offset ||
                    x.source > pendingBytes.size() || x.bytes > pendingBytes.size() - x.source ||
                    !reserve(x.bytes, 4, at)) { valid = false; break; }
                bCopies.push_back({&x, at, live});
                previousEnd = x.offset + x.bytes;
            }
            if (valid) {
                const buffer_barrier toCopy{w.buffer, before, state::copy_dst,
                    live ? queue_type::graphics : queue_type::copy, queue_type::copy};
                bBefore.push_back(toCopy);
                if (live) bRelease.push_back(toCopy);
                bAfter.push_back({w.buffer, state::copy_dst, w.state, queue_type::copy, queue_type::graphics});
            } else { next = saved; bCopies.resize(savedCopies); }
            first = end;
        }
        for (const auto& w : imageWrites) iOrder.push_back(&w);
        if (!std::is_sorted(iOrder.begin(), iOrder.end(), TextureWriteLess))
            std::sort(iOrder.begin(), iOrder.end(), TextureWriteLess);
        const auto& gran = Caps().limits.copy_image_granularity;
        for (size_t first = 0; first < iOrder.size();) {
            size_t end = first + 1;
            const auto& w = *iOrder[first];
            while (end < iOrder.size() && iOrder[end]->texture == w.texture) ++end;
            const auto* desc = device->get_desc(w.texture);
            const auto known = textureStates.find(w.texture.value);
            const auto before = known == textureStates.end() ? state::undefined : known->second;
            const bool live = before != state::undefined;
            bool valid = desc && known != textureStates.end() && !desc->cross_queue && desc->samples == 1 &&
                has(desc->usage, texture_usage::sampled) &&
                has(desc->usage, texture_usage::copy_dst) && !has(desc->usage, texture_usage::storage) &&
                !has(desc->usage, texture_usage::color_target) && !has(desc->usage, texture_usage::depth_target) &&
                (!live || before == state::shader_read);
            const auto saved = next;
            const auto savedCopies = iCopies.size();
            const auto fi = desc ? get_format_info(desc->format) : format_info{};
            valid &= !fi.depth && fi.bytes_per_block && fi.block_width && fi.block_height &&
                (fi.bytes_per_block & (fi.bytes_per_block - 1)) == 0;
            if (valid) valid = !TextureWritesOverlap(std::span<const ImageWrite* const>(iOrder).subspan(first, end - first));
            // Vulkan reports granularity in compressed blocks for BC images.
            // DX12's unit granularity also respects the format block boundary.
            const uint64_t gx = uint64_t{gran[0]} * fi.block_width;
            const uint64_t gy = uint64_t{gran[1]} * fi.block_height;
            for (size_t i = first; valid && i < end; ++i) {
                const auto& x = *iOrder[i];
                uint64_t at = 0;
                const uint64_t bytes = x.ByteSize();
                if (x.staged || x.mip >= desc->mips || x.mip >= 32 || x.layer >= TextureSlices(*desc, x.mip)) { valid = false; break; }
                const uint32_t mw = std::max(1u, desc->width >> x.mip), mh = std::max(1u, desc->height >> x.mip);
                if (!x.width || !x.height || x.x > mw || x.width > mw - x.x || x.y > mh || x.height > mh - x.y ||
                    x.blockRows != (x.height - 1) / fi.block_height + 1 ||
                    x.rowBytes < ((uint64_t{x.width} + fi.block_width - 1) / fi.block_width) * fi.bytes_per_block || x.rowBytes % fi.bytes_per_block ||
                    !AlignedRegion(x.x, x.width, mw, gx) || !AlignedRegion(x.y, x.height, mh, gy) ||
                    (desc->dim == texture_dim::tex3d && !AlignedRegion(x.layer, 1, TextureSlices(*desc, x.mip), gran[2])) ||
                    x.source > pendingBytes.size() || bytes > pendingBytes.size() - x.source ||
                    !reserve(bytes, std::max<uint64_t>(alignment, fi.bytes_per_block), at)) { valid = false; break; }
                iCopies.push_back({&x, at, live});
            }
            if (valid) {
                texture_barrier b{};
                b.texture = w.texture; b.before = before; b.after = state::copy_dst;
                b.src_queue = live ? queue_type::graphics : queue_type::copy; b.dst_queue = queue_type::copy;
                iBefore.push_back(b);
                if (live) iRelease.push_back(b);
                b.before = state::copy_dst; b.after = state::shader_read;
                b.src_queue = queue_type::copy; b.dst_queue = queue_type::graphics;
                iAfter.push_back(b);
            } else { next = saved; iCopies.resize(savedCopies); }
            first = end;
        }
        // Tiny batches cost more in queue submits than a graphics-list upload.
        if (next - start < kMinAsyncBytes) return;
        if (next > slot.size) {
            if (slot.used) return;
            buffer_desc bd{}; bd.size = std::min(limit, std::max<uint64_t>(2ull << 20, AlignUp(next, 1ull << 20)));
            bd.usage = buffer_usage::copy_src; bd.memory = memory_class::upload; bd.name = "live transfer staging";
            const auto h = device->create_buffer(bd);
            if (!h) return;
            auto* data = device->map(h);
            if (!data) { device->destroy(h); return; }
            if (slot.buffer) device->destroy(slot.buffer);
            slot = {h, data, bd.size, 0};
        }
        // Fresh destinations can be copied while the preceding graphics frame
        // is still running. A mixed batch otherwise waits for ALL live releases
        // before starting even its independent copies. Split only substantial
        // workloads: one extra submit is not worthwhile for small fresh writes.
        const bool release = !bRelease.empty() || !iRelease.empty();
        uint64_t freshBytes = 0, liveBytes = 0;
        for (const auto& c : bCopies) (c.live ? liveBytes : freshBytes) += c.write->bytes;
        for (const auto& c : iCopies) (c.live ? liveBytes : freshBytes) += c.write->ByteSize();
        const bool wantSplit = release && freshBytes >= (1ull << 20) && liveBytes >= kMinAsyncBytes;
        // Allocate every required list before recording ownership transitions.
        auto* releaseList = release ? device->acquire_command_list(queue_type::graphics) : nullptr;
        auto* copyList = device->acquire_command_list(queue_type::copy);
        auto* acquireList = deferred ? &list : device->acquire_command_list(queue_type::graphics);
        if ((release && !releaseList) || !copyList || !acquireList) return;
        auto* freshList = wantSplit ? device->acquire_command_list(queue_type::copy) : nullptr;
        const bool split = freshList != nullptr;
        StagingCopyRange run;
        const auto copyRun = [&](const StagingCopyRange& r) {
            std::memcpy(slot.data + r.target, &pendingBytes[r.source], r.bytes);
        };
        for (const auto& c : bCopies)
            AppendStagingCopy(run, {c.write->source, c.at, c.write->bytes}, copyRun);
        for (const auto& c : iCopies)
            AppendStagingCopy(run, {c.write->source, c.at, c.write->ByteSize()}, copyRun);
        if (run.bytes) copyRun(run);
        device->flush(slot.buffer, start, next - start);

        // Plan disjoint destination groups once. Workers share only immutable
        // descriptors and the staging buffer; a whole texture (including every
        // mip/layer and its ownership handoff) always stays on one worker.
        struct TransferGroup {
            size_t first, end; // cumulative copy count, for balanced partitioning
            size_t begin, finish, barrier;
            bool image;
        };
        static thread_local std::vector<TransferGroup> transferGroups;
        transferGroups.clear();
        size_t work = 0;
        for (size_t first = 0, bi = 0; first < bCopies.size(); ++bi) {
            size_t end = first + 1;
            while (end < bCopies.size() && bCopies[end].write->buffer == bCopies[first].write->buffer) ++end;
            transferGroups.push_back({work, work + end - first, first, end, bi, false});
            work += end - first; first = end;
        }
        for (size_t first = 0, ii = 0; first < iCopies.size(); ++ii) {
            size_t end = first + 1;
            while (end < iCopies.size() && iCopies[end].write->texture == iCopies[first].write->texture) ++end;
            transferGroups.push_back({work, work + end - first, first, end, ii, true});
            work += end - first; first = end;
        }
        struct TransferTask {
            std::span<const TransferGroup> groups;
            std::span<const BufferCopy> buffers;
            std::span<const ImageCopy> images;
            std::span<const buffer_barrier> bIn, bOut;
            std::span<const texture_barrier> iIn, iOut;
            buffer_handle source;
            conduit::device* dev;
        };
        const auto recordTask = [](command_list& cmd, void* ptr) noexcept {
            const auto& task = *static_cast<const TransferTask*>(ptr);
            // Scratch belongs to the recording thread, not the submission thread.
            static thread_local std::vector<buffer_barrier> beforeB, afterB;
            static thread_local std::vector<texture_barrier> beforeI, afterI;
            static thread_local std::vector<buffer_texture_copy> regions;
            beforeB.clear(); afterB.clear(); beforeI.clear(); afterI.clear();
            for (const auto& group : task.groups) {
                if (group.image) {
                    beforeI.push_back(task.iIn[group.barrier]); afterI.push_back(task.iOut[group.barrier]);
                } else {
                    beforeB.push_back(task.bIn[group.barrier]); afterB.push_back(task.bOut[group.barrier]);
                }
            }
            cmd.barrier(beforeI, beforeB);
            for (const auto& group : task.groups) {
                if (group.image) {
                    regions.clear();
                    const auto tex = task.images[group.begin].write->texture;
                    const auto* desc = task.dev->get_desc(tex);
                    for (size_t i = group.begin; i < group.finish; ++i) {
                        const auto& copy = task.images[i];
                        regions.push_back(ImageRegion(*copy.write, *desc, copy.at));
                    }
                    cmd.copy_buffer_to_texture(tex, task.source, regions);
                } else {
                    submission::CopyRange merged{};
                    const auto emit = [&] {
                        if (merged.bytes) cmd.copy_buffer(merged.dst, merged.dstOffset, merged.src, merged.srcOffset, merged.bytes);
                    };
                    for (size_t i = group.begin; i < group.finish; ++i) {
                        const auto& copy = task.buffers[i];
                        const submission::CopyRange r{copy.write->buffer, task.source, copy.write->offset, copy.at, copy.write->bytes};
                        if (!submission::MergeCopy(merged, r)) { emit(); merged = r; }
                    }
                    emit();
                }
            }
            cmd.barrier(afterI, afterB);
        };
        static thread_local std::vector<TransferGroup> batchGroups;
        const auto recordBatch = [&](command_list*& serial, bool live) -> std::span<command_list* const> {
            batchGroups.clear();
            size_t total = 0;
            for (auto group : transferGroups) {
                const bool groupLive = group.image ? iCopies[group.begin].live : bCopies[group.begin].live;
                if (split && groupLive != live) continue;
                group.first = total;
                total += group.finish - group.begin;
                group.end = total;
                batchGroups.push_back(group);
            }
            const auto makeTask = [&](std::span<const TransferGroup> groups) {
                return TransferTask{groups, bCopies, iCopies, bBefore, bAfter, iBefore, iAfter, slot.buffer, device.get()};
            };
            if (settings.parallelUploads && batchGroups.size() >= 4 && total >= 32) {
                if (!uploadRecorder) uploadRecorder = std::make_unique<parallel_recorder>(3);
                std::array<submission::WorkRange, 4> ranges{};
                std::array<TransferTask, 4> tasks{};
                std::array<recording_job, 4> jobs{};
                const size_t count = submission::PartitionGroups(std::span<const TransferGroup>(batchGroups), ranges);
                for (size_t i = 0; i < count; ++i) {
                    tasks[i] = makeTask(std::span<const TransferGroup>(batchGroups).subspan(ranges[i].first, ranges[i].end - ranges[i].first));
                    jobs[i] = {recordTask, &tasks[i]};
                }
                const auto lists = uploadRecorder->record(*device, queue_type::copy, std::span(jobs).first(count), true);
                if (std::ranges::none_of(lists, [](auto* cmd) { return !cmd; })) return lists;
            }
            auto task = makeTask(batchGroups);
            recordTask(*serial, &task);
            return std::span<command_list* const>(&serial, 1);
        };
        if (split) {
            const auto freshLists = recordBatch(freshList, false);
            // Final copy completion covers every earlier list on this queue.
            device->submit(queue_type::copy, submit_desc{freshLists, {}, {}, false});
        }
        fence_op released{};
        if (release) {
            // On an aliased lane, start compute after the independent fresh
            // copy but BEFORE the live batch waits for its graphics release.
            // Pure fresh batches run before deferred compute at frame start.
            SubmitDeferredTerrainCompute();
            releaseList->barrier(iRelease, bRelease);
            released = {transferReleaseFence, ++transferReleaseValue};
            device->submit(queue_type::graphics, submit_desc{std::span<command_list* const>(&releaseList, 1), {}, std::span(&released, 1), false});
        }
        const auto copyLists = recordBatch(copyList, true);
        // One acquisition for both batches; copy queue FIFO means the last
        // completion covers every preceding copy, including the fresh batch.
        acquireList->barrier(iAfter, bAfter);
        const fence_op copied{transferFence, ++transferValue};
        const auto waits = release ? std::span<const fence_op>(&released, 1) : std::span<const fence_op>{};
        device->submit(queue_type::copy, submit_desc{copyLists, waits, std::span(&copied, 1), false});
        if (deferred) *deferred = copied;
        else device->submit(queue_type::graphics, submit_desc{std::span<command_list* const>(&acquireList, 1), std::span(&copied, 1), {}, false});
        slot.used = next;
        for (const auto& b : bAfter) { bufferStates[b.buffer.value] = b.after; freshBuffers.erase(b.buffer.value); }
        for (const auto& b : iAfter) textureStates[b.texture.value] = b.after;
        // Groups are already sorted by handle. No per-resource hash-node allocations.
        std::erase_if(bufferWrites, [&](const auto& w) {
            const auto it = std::lower_bound(bAfter.begin(), bAfter.end(), w.buffer.value,
                [](const buffer_barrier& b, uint32_t id) { return b.buffer.value < id; });
            return it != bAfter.end() && it->buffer == w.buffer;
        });
        std::erase_if(imageWrites, [&](const auto& w) {
            const auto it = std::lower_bound(iAfter.begin(), iAfter.end(), w.texture.value,
                [](const texture_barrier& b, uint32_t id) { return b.texture.value < id; });
            return it != iAfter.end() && it->texture == w.texture;
        });
    }

    void Gpu::Flush(command_list& list) {
        FlushImpl(list, nullptr);
    }

    void Gpu::FlushImpl(command_list& list, fence_op* completion) {
        liveUploadWindow = false;
        // Stage before any copy is recorded: if the scatter cannot run in this
        // list, its writes still become ordinary copies of this flush.
        if (!scatterWrites.empty() && !StageScatter(list))
            DemoteAllScatter();
        FlushFreshUploads(list, completion);
        freshBuffers.clear(); // A resource can only be fresh before its first flush/use.
        if (bufferWrites.empty() && imageWrites.empty()) {
            pendingBytes.clear();
            RecordScatter(list);
            return;
        }
        uint64_t align = std::max<uint64_t>(256, Caps().limits.copy_offset_alignment);
        // Both the staging batch start and its GPU base must preserve alignment
        // for formats with non-power-of-two texel sizes (e.g. RGB32).
        for (const auto& w : imageWrites)
            if (!w.staged)
                if (const auto* td = device->get_desc(w.texture))
                    align = std::lcm<uint64_t>(align, std::max(1u, FormatBytes(td->format)));
        constexpr uint64_t kBatchBytes = 32ull << 20;
        struct Batch {
            uint64_t begin, end;
            RingSlice slice;
        };
        static thread_local std::vector<Batch> batches;
        batches.clear();
        {
            static thread_local std::vector<std::pair<uint64_t, uint64_t>> ranges;
            ranges.clear();
            ranges.reserve(bufferWrites.size() + imageWrites.size());
            for (const BufferWrite& w : bufferWrites)
                if (!w.staged)
                    ranges.emplace_back(w.source, w.source + w.bytes);
            for (const ImageWrite& w : imageWrites)
                if (!w.staged) ranges.emplace_back(w.source, w.source + w.ByteSize());
            if (!std::ranges::is_sorted(ranges))
                std::ranges::sort(ranges);
            for (const auto& [from, to] : ranges) {
                // Once async uploads remove writes, large holes can remain in the CPU
                // staging array. Do not upload those holes again to a graphics ring.
                if (batches.empty() || to - batches.back().begin > kBatchBytes ||
                    (from > batches.back().end && from - batches.back().end > std::max<uint64_t>(4096, align))) {
                    batches.push_back({from / align * align, to, {}});
                    continue;
                }
                batches.back().end = std::max(batches.back().end, to);
            }
        }
        bool lost = false;
        for (Batch& b : batches) {
            b.slice = Ring(b.end - b.begin, align);
            if (!b.slice.data) {
                lost = true;
                Log("gpu", "upload staging of {} MB could not be allocated: those writes are dropped",
                    (b.end - b.begin) >> 20);
                continue;
            }
            std::memcpy(b.slice.data, &pendingBytes[b.begin], b.end - b.begin);
        }
        const auto stagingFor = [&](uint64_t source, conduit::buffer_handle& buffer, uint64_t& offset) {
            const size_t index = submission::FindStagingBatch(std::span<const Batch>(batches), source);
            if (index == batches.size() || !batches[index].slice.data)
                return false;
            const Batch& b = batches[index];
            buffer = b.slice.buffer;
            offset = b.slice.offset + (source - b.begin);
            return true;
        };
        if (lost) {
            bufferWrites.erase(std::remove_if(bufferWrites.begin(), bufferWrites.end(),
                                              [&](const BufferWrite& w) {
                                                  conduit::buffer_handle b;
                                                  uint64_t o = 0;
                                                  return !w.staged && !stagingFor(w.source, b, o);
                                              }),
                               bufferWrites.end());
            imageWrites.erase(std::remove_if(imageWrites.begin(), imageWrites.end(),
                                             [&](const ImageWrite& w) {
                                                 conduit::buffer_handle b;
                                                 uint64_t o = 0;
                                                 return !w.staged && !stagingFor(w.source, b, o);
                                             }),
                              imageWrites.end());
        }

        static thread_local std::vector<buffer_barrier> toCopy, toUse;
        static thread_local std::vector<texture_barrier> texToCopy, texToUse;
        toCopy.clear(); toUse.clear(); texToCopy.clear(); texToUse.clear();
        bufferWrites.erase(
            std::remove_if(bufferWrites.begin(), bufferWrites.end(),
                           [&](const BufferWrite& w) { return device->get_desc(w.buffer) == nullptr; }),
            bufferWrites.end());
        imageWrites.erase(
            std::remove_if(imageWrites.begin(), imageWrites.end(),
                           [&](const ImageWrite& w) { return device->get_desc(w.texture) == nullptr; }),
            imageWrites.end());
        static thread_local FrameIdSet seenBuffers;
        seenBuffers.Clear();
        for (const BufferWrite& w : bufferWrites) {

            if (!seenBuffers.Insert(w.buffer.value))
                continue;
            const auto known = bufferStates.find(w.buffer.value);
            toCopy.push_back(
                {w.buffer, known == bufferStates.end() ? state::undefined : known->second, state::copy_dst});
            toUse.push_back({w.buffer, state::copy_dst, w.state});
            bufferStates[w.buffer.value] = w.state;
        }
        static thread_local std::vector<texture_handle> touched;
        touched.clear();
        static thread_local FrameIdSet seenTextures;
        seenTextures.Clear();
        for (const ImageWrite& w : imageWrites) {
            if (!seenTextures.Insert(w.texture.value))
                continue;
            touched.push_back(w.texture);
            const state from = StateOf(w.texture);
            texture_barrier b;
            b.texture = w.texture;
            b.before = from;
            b.after = state::copy_dst;
            texToCopy.push_back(b);
            b.before = state::copy_dst;
            b.after = state::shader_read;
            texToUse.push_back(b);
        }
        // Copies to overlapping destinations need a transfer-write dependency,
        // not just submission order on Vulkan. Identify only affected resources;
        // ordinary disjoint terrain uploads keep the coalesced fast path.
        static thread_local std::vector<uint32_t> orderedBuffers, orderedImages;
        orderedBuffers.clear(); orderedImages.clear();
        if ((Api() == api::vulkan || Api() == api::none) && toCopy.size() < bufferWrites.size()) {
            static thread_local std::vector<const BufferWrite*> byOffset;
            byOffset.clear();
            for (const auto& w : bufferWrites) byOffset.push_back(&w);
            const auto less = [](const BufferWrite* a, const BufferWrite* b) {
                return std::tie(a->buffer.value, a->offset) < std::tie(b->buffer.value, b->offset);
            };
            if (!std::is_sorted(byOffset.begin(), byOffset.end(), less))
                std::sort(byOffset.begin(), byOffset.end(), less);
            for (size_t first = 0; first < byOffset.size();) {
                const auto id = byOffset[first]->buffer.value;
                uint64_t endOffset = 0;
                bool overlaps = false;
                size_t i = first;
                for (; i < byOffset.size() && byOffset[i]->buffer.value == id; ++i) {
                    const auto& w = *byOffset[i];
                    overlaps |= w.offset < endOffset;
                    endOffset = std::max(endOffset, w.offset + w.bytes);
                }
                if (overlaps) orderedBuffers.push_back(id);
                first = i;
            }
        }
        if (texToCopy.size() < imageWrites.size()) {
            static thread_local std::vector<const ImageWrite*> byRegion;
            byRegion.clear();
            for (const auto& w : imageWrites) byRegion.push_back(&w);
            if (!std::is_sorted(byRegion.begin(), byRegion.end(), TextureWriteLess))
                std::sort(byRegion.begin(), byRegion.end(), TextureWriteLess);
            for (size_t first = 0; first < byRegion.size();) {
                size_t end = first + 1;
                const auto id = byRegion[first]->texture.value;
                while (end < byRegion.size() && byRegion[end]->texture.value == id) ++end;
                if (TextureWritesOverlap(std::span<const ImageWrite* const>(byRegion).subspan(first, end - first)))
                    orderedImages.push_back(id);
                first = end;
            }
        }
        list.barrier(texToCopy, toCopy);
        if (!orderedBuffers.empty()) seenBuffers.Clear();
        if (!orderedImages.empty()) seenTextures.Clear();
        // Coalesce adjacent source AND destination ranges without changing write order.
        submission::CopyRange pending{};
        const auto emit = [&] {
            if (pending.bytes)
                list.copy_buffer(pending.dst, pending.dstOffset, pending.src, pending.srcOffset, pending.bytes);
            pending = {};
        };
        for (const BufferWrite& w : bufferWrites) {
            conduit::buffer_handle from = w.staged;
            uint64_t at = w.source;
            if (!from && !stagingFor(w.source, from, at))
                continue;
            const submission::CopyRange next{w.buffer, from, w.offset, at, w.bytes};
            if (!orderedBuffers.empty() && std::binary_search(orderedBuffers.begin(), orderedBuffers.end(), w.buffer.value)) {
                emit();
                if (!seenBuffers.Insert(w.buffer.value))
                    list.barrier(buffer_barrier{w.buffer, state::copy_dst, state::copy_dst});
                list.copy_buffer(next.dst, next.dstOffset, next.src, next.srcOffset, next.bytes);
                continue;
            }
            if (!submission::MergeCopy(pending, next)) {
                emit();
                pending = next;
            }
        }
        emit();
        // Backend copy calls accept multiple regions. Batch disjoint consecutive
        // writes sharing a source and destination; never batch overlapping regions.
        std::array<buffer_texture_copy, 16> imageBatch{};
        size_t imageCount = 0;
        texture_handle imageTarget{};
        buffer_handle imageSource{};
        const auto emitImages = [&] {
            if (imageCount) list.copy_buffer_to_texture(imageTarget, imageSource,
                std::span<const buffer_texture_copy>(imageBatch.data(), imageCount));
            imageCount = 0;
        };
        for (const ImageWrite& w : imageWrites) {
            conduit::buffer_handle from = w.staged;
            uint64_t at = w.source;
            if (!from && !stagingFor(w.source, from, at)) continue;
            const auto* td = device->get_desc(w.texture);
            if (!td) continue;
            const auto c = ImageRegion(w, *td, at);
            if (!orderedImages.empty() && std::binary_search(orderedImages.begin(), orderedImages.end(), w.texture.value)) {
                emitImages();
                if (!seenTextures.Insert(w.texture.value) && (Api() == api::vulkan || Api() == api::none)) {
                    texture_barrier b{}; b.texture = w.texture; b.before = b.after = state::copy_dst;
                    list.barrier(b);
                }
                list.copy_buffer_to_texture(w.texture, from, std::span<const buffer_texture_copy>(&c, 1));
                continue;
            }
            if (imageTarget != w.texture || imageSource != from || imageCount == imageBatch.size()) {
                emitImages(); imageTarget = w.texture; imageSource = from;
            }
            imageBatch[imageCount++] = c;
        }
        emitImages();
        list.barrier(texToUse, toUse);
        for (const texture_handle& t : touched)
            textureStates[t.value] = state::shader_read;
        bufferWrites.clear();
        imageWrites.clear();
        pendingBytes.clear();
        RecordScatter(list);

        // ReclaimUploadMemory shrinks idle staging at frame boundaries instead of
        // reallocating on every large upload.
    }

    bool Gpu::ScatterSupported() {
        if (!device)
            return false; // decided once a device exists; Shutdown resets the decision
        if (scatter.supported >= 0)
            return scatter.supported == 1;
        scatter.supported = 0;
        if ((Api() != api::d3d12 && Api() != api::vulkan) || std::getenv("PERLIN_NO_TEXTURE_SCATTER") ||
            !Caps().features.compute_dispatch || !ringStorage || SeparateIndexBuffers() ||
            Caps().limits.max_push_constant_bytes < 4 * sizeof(uint32_t) ||
            !has(Caps().format_support(format::rgba8_unorm), format_use::storage))
            return false;
        const program_info* info = library.find("atlas_scatter");
        if (!info)
            return false;
        const auto code = library.code(*info, shader_stage::compute, target);
        if (code.empty())
            return false;
        shader_desc sd;
        sd.stage = shader_stage::compute;
        sd.format = shader_library::format_for(target);
        sd.code = code;
        sd.entry = shader_library::entry_for(shader_stage::compute, target);
        sd.name = "atlas_scatter";
        scatter.shader = device->create_shader(sd);
        const bind_layout_entry entries[] = {
            {0, binding_type::storage_buffer, shader_stage::compute},
            {1, binding_type::storage_texture_rw, shader_stage::compute, 1, texture_dim::tex2d_array},
        };
        bind_layout_desc bl;
        bl.entries = entries;
        bl.name = "texture scatter bindings";
        if (scatter.shader)
            scatter.bindLayout = device->create_bind_layout(bl);
        pipeline_layout_desc pl;
        pl.sets[0] = scatter.bindLayout;
        pl.push_constant_bytes = 4 * sizeof(uint32_t);
        pl.push_constant_stages = shader_stage::compute;
        pl.name = "texture scatter layout";
        if (scatter.bindLayout)
            scatter.layout = device->create_pipeline_layout(pl);
        compute_pipeline_desc cp;
        cp.compute = scatter.shader;
        cp.layout = scatter.layout;
        cp.name = "atlas_scatter";
        if (scatter.layout)
            scatter.pipeline = device->create_compute_pipeline(cp);
        if (!scatter.pipeline || device->get_pipeline_status(scatter.pipeline) == pipeline_status::failed) {
            DestroyScatterPipeline();
            scatter.supported = 0;
            Log("gpu", "texture scatter unavailable; animated textures use copies");
            return false;
        }
        scatter.supported = 1;
        return true;
    }

    void Gpu::DestroyScatterPipeline() {
        if (device) {
            if (scatter.pipeline)
                device->destroy(scatter.pipeline);
            if (scatter.layout)
                device->destroy(scatter.layout);
            if (scatter.bindLayout)
                device->destroy(scatter.bindLayout);
            if (scatter.shader)
                device->destroy(scatter.shader);
        }
        scatter = {};
    }

    texture_usage Gpu::ScatterUsage() {
        return ScatterSupported() ? texture_usage::storage : texture_usage::none;
    }

    void Gpu::ScatterTexture(texture_handle texture, uint32_t layer, uint32_t x, uint32_t y, uint32_t width,
                             uint32_t height, const void* rgba, uint32_t rowBytes, uint32_t mip) {
        const texture_desc* td = device && texture ? device->get_desc(texture) : nullptr;
        const uint32_t pitch = rowBytes ? rowBytes : width * 4;
        bool eligible = td && rgba && scatter.supported == 1 && td->format == format::rgba8_unorm &&
                        has(td->usage, texture_usage::storage) && td->samples == 1 &&
                        (td->dim == texture_dim::tex2d_array || td->dim == texture_dim::tex2d) &&
                        mip < td->mips && layer < TextureSlices(*td, mip) && width && height &&
                        pitch >= width * 4;
        if (eligible) {
            const uint32_t mw = std::max(1u, td->width >> mip), mh = std::max(1u, td->height >> mip);
            eligible = mw <= kScatterMaxExtent && mh <= kScatterMaxExtent && x < mw && y < mh &&
                       width <= mw - x && height <= mh - y;
        }
        // Pending copies to this texture must land first: keep the whole texture on copies.
        for (size_t i = 0; eligible && i < imageWrites.size(); ++i)
            eligible = imageWrites[i].texture != texture;
        const ScatterWrite w{texture.value, mip, layer, x, y, width, height, scatterTexels.size()};
        if (eligible) {
            // Stores of one dispatch are unordered; overlapping writes keep their order as copies.
            const bool overlaps = std::ranges::any_of(
                scatterWrites, [&](const ScatterWrite& other) { return ScatterWritesOverlap(w, other); });
            if (overlaps) {
                DemoteScatter(texture.value);
                eligible = false;
            }
        }
        if (!eligible) {
            WriteTexture(texture, layer, x, y, width, height, rgba, rowBytes, mip);
            return;
        }
        scatterTexels.resize(w.texel + size_t{width} * height);
        const auto* src = static_cast<const uint8_t*>(rgba);
        for (uint32_t row = 0; row < height; ++row)
            std::memcpy(scatterTexels.data() + w.texel + size_t{row} * width, src + size_t{row} * pitch,
                        size_t{width} * 4);
        scatterWrites.push_back(w);
    }

    void Gpu::DemoteScatter(uint32_t texture) {
        std::vector<ScatterWrite> moved;
        std::erase_if(scatterWrites, [&](const ScatterWrite& w) {
            if (w.texture != texture)
                return false;
            moved.push_back(w);
            return true;
        });
        // The WriteTexture calls below re-enter here with nothing to move; only
        // this call may release the texels it is still reading.
        if (moved.empty())
            return;
        for (const ScatterWrite& w : moved)
            WriteTexture(texture_handle{w.texture}, w.layer, w.x, w.y, w.width, w.height,
                         scatterTexels.data() + w.texel, w.width * 4, w.mip);
        if (scatterWrites.empty())
            scatterTexels.clear();
    }

    void Gpu::DemoteAllScatter() {
        std::vector<ScatterWrite> moved;
        moved.swap(scatterWrites);
        scatterStaged.clear();
        for (const ScatterWrite& w : moved)
            WriteTexture(texture_handle{w.texture}, w.layer, w.x, w.y, w.width, w.height,
                         scatterTexels.data() + w.texel, w.width * 4, w.mip);
        scatterTexels.clear();
    }

    bool Gpu::StageScatter(command_list& list) {
        scatterStaged.clear();
        if (list.queue() != queue_type::graphics || !frameOpen || scatter.supported != 1 || !ringStorage ||
            device->get_pipeline_status(scatter.pipeline) != pipeline_status::ready)
            return false;
        static thread_local std::vector<uint32_t> order;
        static thread_local std::vector<ScatterBatch> batches;
        PlanScatterBatches(scatterWrites, order, batches);
        const uint64_t align = std::max<uint64_t>(256, Caps().limits.storage_buffer_alignment);
        for (const ScatterBatch& batch : batches) {
            const uint64_t bytes = batch.words * sizeof(uint32_t);
            const RingSlice slice = Ring(bytes, align);
            if (!slice.data || !ringStorage) {
                scatterStaged.clear();
                return false;
            }
            PackScatterBatch(batch, order, scatterWrites, scatterTexels,
                             reinterpret_cast<uint32_t*>(slice.data));
            bind_group_entry entries[2]{};
            entries[0].binding = 0;
            entries[0].buffer = {slice.buffer, slice.offset, bytes};
            entries[1].binding = 1;
            entries[1].texture.texture = texture_handle{batch.texture};
            entries[1].texture.range = {batch.mip, 1, 0, 0};
            // A plain 2D texture is written through a one-layer array view.
            entries[1].texture.view_dim = texture_dim::tex2d_array;
            bind_group_desc bg;
            bg.layout = scatter.bindLayout;
            bg.entries = entries;
            bg.per_frame = true;
            bg.name = "texture scatter group";
            const bind_group_handle group = device->create_bind_group(bg);
            if (!group) {
                scatterStaged.clear();
                return false;
            }
            scatterStaged.push_back({batch, group});
        }
        scatterWrites.clear();
        scatterTexels.clear();
        return true;
    }

    void Gpu::RecordScatter(command_list& list) {
        if (scatterStaged.empty())
            return;
        static thread_local std::vector<texture_barrier> toWrite, toRead;
        toWrite.clear();
        toRead.clear();
        for (const ScatterStaged& s : scatterStaged) {
            const texture_handle t{s.batch.texture};
            if (std::ranges::any_of(toWrite, [&](const texture_barrier& b) { return b.texture == t; }))
                continue;
            texture_barrier b{};
            b.texture = t;
            b.before = StateOf(t);
            b.after = state::shader_write;
            toWrite.push_back(b);
            b.before = state::shader_write;
            b.after = state::shader_read;
            toRead.push_back(b);
        }
        list.begin_debug_label("texture scatter", 0xFF40C090u);
        list.barrier(toWrite, {});
        list.set_pipeline(scatter.pipeline);
        for (const ScatterStaged& s : scatterStaged) {
            const uint32_t push[4] = {s.batch.count, 0, 0, 0};
            list.set_bind_group(0, s.group);
            list.push_constants(push, sizeof(push));
            list.dispatch((s.batch.maxWidth + kScatterGroupSize - 1) / kScatterGroupSize,
                          (s.batch.maxHeight + kScatterGroupSize - 1) / kScatterGroupSize, s.batch.count);
        }
        list.barrier(toRead, {});
        list.end_debug_label();
        for (const texture_barrier& b : toRead)
            textureStates[b.texture.value] = state::shader_read;
        scatterStaged.clear();
    }
}

namespace perlin::gpu {
    std::vector<std::vector<uint8_t>> Gpu::ReadTextures(std::span<const texture_handle> textures) {
        std::vector<std::vector<uint8_t>> out(textures.size());
        const uint64_t pitchAlign = std::max<uint64_t>(1, Caps().limits.copy_row_pitch_alignment);
        const uint64_t offsetAlign = std::max<uint64_t>(16, Caps().limits.copy_offset_alignment);
        std::vector<std::vector<buffer_texture_copy>> copies(textures.size());
        uint64_t total = 0;
        for (size_t i = 0; i < textures.size(); ++i) {
            const texture_desc* td = textures[i] ? device->get_desc(textures[i]) : nullptr;
            if (!td || td->format != format::rgba8_unorm || td->depth_or_layers != 1 || td->samples != 1 ||
                !ui_texture::PackedBytes(td->width, td->height, td->mips)) continue;
            for (uint32_t mip = 0; mip < td->mips; ++mip) {
                buffer_texture_copy c{};
                c.mip = mip;
                c.width = ui_texture::MipExtent(td->width, mip);
                c.height = ui_texture::MipExtent(td->height, mip);
                const auto pitch = AlignUp(uint64_t{c.width} * 4, pitchAlign);
                if (pitch > UINT32_MAX) return out;
                c.buffer_row_pitch = static_cast<uint32_t>(pitch);
                total = AlignUp(total, offsetAlign);
                c.buffer_offset = total;
                const uint64_t bytes = pitch * c.height;
                if (bytes > UINT64_MAX - total) return out;
                total += bytes;
                copies[i].push_back(c);
            }
        }
        if (!total) return out;
        buffer_desc bd;
        bd.size = total;
        bd.usage = buffer_usage::copy_dst;
        bd.memory = memory_class::readback;
        bd.name = "texture snapshot";
        const buffer_handle readback = device->create_buffer(bd);
        if (!readback) return out;
        command_list* list = device->acquire_command_list(queue_type::graphics);
        Flush(*list);
        for (size_t i = 0; i < textures.size(); ++i) {
            if (copies[i].empty()) continue;
            const state resting = StateOf(textures[i]);
            Transition(*list, textures[i], state::copy_src);
            list->copy_texture_to_buffer(readback, textures[i], copies[i]);
            Transition(*list, textures[i], resting == state::undefined ? state::shader_read : resting);
        }
        FlushRings();
        device->submit(queue_type::graphics, list);
        device->wait_idle();
        device->invalidate(readback, 0, total);
        if (const uint8_t* mapped = device->map(readback)) {
            for (size_t i = 0; i < textures.size(); ++i) {
                if (copies[i].empty()) continue;
                const auto& base = copies[i].front();
                out[i].resize(ui_texture::PackedBytes(base.width, base.height, static_cast<uint32_t>(copies[i].size())));
                size_t offset = 0;
                for (const auto& c : copies[i]) {
                    const size_t row = static_cast<size_t>(c.width) * 4;
                    for (uint32_t y = 0; y < c.height; ++y) {
                        std::memcpy(out[i].data() + offset, mapped + c.buffer_offset + uint64_t{c.buffer_row_pitch} * y, row);
                        offset += row;
                    }
                }
            }
        }
        device->destroy(readback);
        return out;
    }

    std::vector<std::vector<uint8_t>> Gpu::ReadBuffers(std::span<const BufferSource> sources) {
        std::vector<std::vector<uint8_t>> out(sources.size());
        uint64_t total = 0;
        std::vector<uint64_t> at(sources.size());
        for (size_t i = 0; i < sources.size(); i++) {
            at[i] = total;
            if (sources[i].buffer && device->get_desc(sources[i].buffer))
                total += (sources[i].bytes + 255) & ~255ull;
        }
        if (!total)
            return out;
        buffer_desc bd;
        bd.size = total;
        bd.usage = buffer_usage::copy_dst;
        bd.memory = memory_class::readback;
        bd.name = "snapshot";
        const buffer_handle readback = device->create_buffer(bd);
        if (!readback)
            return out;
        command_list* list = device->acquire_command_list(queue_type::graphics);
        Flush(*list);
        std::vector<buffer_barrier> toRead, back;
        for (const BufferSource& s : sources) {
            if (!s.buffer || !device->get_desc(s.buffer))
                continue;
            const auto known = bufferStates.find(s.buffer.value);
            const state from = known == bufferStates.end() ? s.resting : known->second;
            toRead.push_back({s.buffer, from, state::copy_src});
            back.push_back({s.buffer, state::copy_src, from});
        }
        list->barrier({}, toRead);
        for (size_t i = 0; i < sources.size(); i++)
            if (sources[i].buffer && device->get_desc(sources[i].buffer))
                list->copy_buffer(readback, at[i], sources[i].buffer, 0, sources[i].bytes);
        list->barrier({}, back);
        FlushRings();
        device->submit(queue_type::graphics, list);
        device->wait_idle();
        device->invalidate(readback, 0, total);
        if (const uint8_t* mapped = device->map(readback))
            for (size_t i = 0; i < sources.size(); i++)
                if (sources[i].buffer && sources[i].bytes && at[i] + sources[i].bytes <= total)
                    out[i].assign(mapped + at[i], mapped + at[i] + sources[i].bytes);
        device->destroy(readback);
        return out;
    }
}
