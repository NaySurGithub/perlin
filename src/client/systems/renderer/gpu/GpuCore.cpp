#include "client/systems/renderer/gpu/GpuCore.hpp"
#include "util/GraphicsDebugger.hpp"
#include "util/FrameIdSet.hpp"
#include "client/systems/renderer/gpu/SubmissionPlanning.hpp"
#include <filesystem>

#include "util/Log.hpp"
#include "client/systems/renderer/gpu/SafeMode.hpp"
#include <algorithm>
#include <unordered_set>
#include <cstdio>
#include <cstdlib>

#if defined(__EMSCRIPTEN__) && defined(CONDUIT_HAS_GLES)
#if !defined(CONDUIT_WEBGL_INDEX_BUFFER_ABI) || CONDUIT_WEBGL_INDEX_BUFFER_ABI < 2
#error "WebGL needs the corrected Conduit index-buffer backend. Set PERLIN_CONDUIT_DIR to the updated Conduit checkout."
#endif
#endif

namespace perlin::gpu {
    using namespace conduit;

    namespace {
        template<class Options> void ApplyPipelineWorkers(Options& options, uint32_t count) {
            // Newer Conduit versions accept an explicit worker budget; retain
            // compatibility with older separate checkouts.
            if constexpr (requires { options.pipeline_threads = count; })
                options.pipeline_threads = count;
        }
        uint64_t AlignUp(uint64_t v, uint64_t a) {
            return a ? (v + a - 1) / a * a : v;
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
        size_t h = 0;
        for (size_t i = 0; i < kTextureSlots; i++) {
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
        settings.asyncFreshUploads = s.asyncFreshUploads && !s.validation &&
            caps.features.dedicated_copy_queue && caps.features.gpu_queue_waits &&
            (s.api == api::vulkan || s.api == api::d3d12 || s.api == api::none);
        settings.parallelUploads = s.parallelUploads && settings.asyncFreshUploads;
        if (settings.asyncFreshUploads) {
            transferFence = device->create_fence();
            settings.asyncFreshUploads = static_cast<bool>(transferFence);
            transferSlots.resize(settings.framesInFlight);
            settings.parallelUploads &= settings.asyncFreshUploads;
        }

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

        const auto& programs = library.programs();
        vertexShaders.assign(programs.size(), {});
        fragmentShaders.assign(programs.size(), {});
        for (size_t i = 0; i < programs.size(); i++) {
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
        if (library.texture_slots().size() > kTextureSlots)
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
            swapchain = device->create_swapchain(sc);
            if (!swapchain)
                return fail("could not create the swapchain");
            RefreshSurfaceExtent();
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
        device->wait_idle();
        uploadRecorder.reset();
        for (auto& slot : transferSlots)
            if (slot.buffer) device->destroy(slot.buffer);
        transferSlots.clear();
        if (transferFence) device->destroy(transferFence);
        transferFence = {};
        transferValue = 0;
        freshBuffers.clear();
        ClearPipelines();
        for (auto& [set, group] : textureGroups)
            device->destroy(group);
        textureGroups.clear();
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
        if (pipelineLayout)
            device->destroy(pipelineLayout);
        if (uniformLayout)
            device->destroy(uniformLayout);
        if (textureLayout)
            device->destroy(textureLayout);
        pipelineLayout = {};
        uniformLayout = textureLayout = {};
        swapchain.reset();
        device->wait_idle();
        device.reset();
        instance.reset();
        textureStates.clear();
        bufferStates.clear();
        pendingBytes.clear();
        bufferWrites.clear();
        imageWrites.clear();
        frameOpen = false;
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
        return uniformLayout && textureLayout && pipelineLayout;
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
        const auto& programs = library.programs();
        for (size_t i = 0; i < programs.size(); i++)
            if (programs[i].name == name)
                return static_cast<int>(i);
        return -1;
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
        return Pipeline(key).value != 0;
    }

    pipeline_handle Gpu::Pipeline(const PipelineKey& key) {
        if (const auto it = pipelines.find(key); it != pipelines.end())
            return it->second;
        pipeline_handle handle;
        const size_t program = key.program;
        if (program < vertexShaders.size() && vertexShaders[program] && fragmentShaders[program]) {
            graphics_pipeline_desc gd;
            gd.vertex = vertexShaders[program];
            gd.fragment = fragmentShaders[program];
            gd.layout = pipelineLayout;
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
        return handle;
    }

    void Gpu::ClearPipelines() {
        if (!device)
            return;
        for (auto& [key, handle] : pipelines)
            if (handle)
                device->destroy(handle);
        pipelines.clear();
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
            if (r.indexOnly != indexOnly)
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
        if (rings.empty())
            return;
        for (RingChunk& r : rings[FrameSlot()])
            if (r.used)
                device->flush(r.buffer, 0, r.used);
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
        if (slot < transferSlots.size()) transferSlots[slot].used = 0;
        auto& chunks = rings[slot];
        auto& groups = ringGroups[slot];
        constexpr uint32_t kIdleCycles = 240;
        for (size_t i = chunks.size(); i-- > 0;) {
            RingChunk& r = chunks[i];
            const bool oversized = r.size > 2 * settings.ringChunkBytes;
            // A large but actively used buffer is not idle. Retiring it every
            // 240 cycles caused repeated GPU allocations under sustained load.
            r.idle = r.used ? 0 : r.idle + 1;
            if (r.idle < kIdleCycles || (i == 0 && !oversized))
                continue;
            device->destroy(r.buffer);
            if (i < groups.size()) {
                if (groups[i]) device->destroy(groups[i]);
                groups.erase(groups.begin() + static_cast<std::ptrdiff_t>(i));
            }
            chunks.erase(chunks.begin() + static_cast<std::ptrdiff_t>(i));
        }
        for (RingChunk& r : chunks)
            r.used = 0;
        ringCursor[slot] = 0;
        indexRingCursor[slot] = 0;
        frameOpen = true;
    }

    void Gpu::EndFrame() {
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
                std::memcpy(&pendingBytes[at], ring->data + write.source, write.bytes);
                write.source = at;
                write.staged = {};
            }
            std::erase_if(bufferWrites, [](const BufferWrite& w) { return w.bytes == 0; });
        }
        frameOpen = false;
        device->end_frame();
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
        surfaceResize.Acquired(ok, settings.api == api::vulkan);
        if (!ok)
            return false;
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
        if (swapchain)
            swapchain->present();
    }

    bool Gpu::PrepareSurface(uint32_t w, uint32_t h, bool drawable, bool nativeChanged) {
        const SurfaceExtent desired{w, h};
        if (offscreen) {
            if (!desired.Valid())
                return false;
            if (w == targetWidth && h == targetHeight)
                return true;
            device->wait_idle();
            texture_desc td;
            td.format = targetFormat;
            td.width = w;
            td.height = h;
            td.usage = texture_usage::color_target | texture_usage::copy_src | texture_usage::sampled;
            td.name = "offscreen target";
            const texture_handle next = device->create_texture(td);
            if (!next)
                return false;
            DestroyTexture(offscreen);
            offscreen = next;
            targetWidth = w;
            targetHeight = h;
            return true;
        }
        const bool vulkan = settings.api == api::vulkan;
        const auto action = surfaceResize.Plan(desired, drawable, static_cast<bool>(swapchain),
                                               nativeChanged, vulkan);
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
        const bool ok = swapchain->resize(w, h) && swapchain->width() && swapchain->height();
        surfaceResize.Complete(desired, ok);
        if (ok)
            RefreshSurfaceExtent();
        else
            Log("render", "swapchain resize to {}x{} failed; retrying before the next frame", w, h);
        return ok;
    }

    bool Gpu::RecreateSurface(uint32_t w, uint32_t h) {
        if (offscreen || w == 0 || h == 0)
            return false;
        device->wait_idle();
        // Keep the native HWND alive while retiring the old swapchain. In particular, do not
        // destroy a Win32 child surface while the Vulkan presentation engine is using it.
        swapchain.reset();
        swapchain_desc sc;
        sc.window = settings.window;
        sc.width = w;
        sc.height = h;
        sc.image_count = std::max(2u, settings.framesInFlight + 1);
        sc.present = settings.present;
        sc.hdr = settings.hdr;
        sc.allow_sampling = true;
        swapchain = device->create_swapchain(sc);
        const bool ok = swapchain && swapchain->width() && swapchain->height();
        surfaceResize.Complete({w, h}, ok);
        if (ok)
            RefreshSurfaceExtent();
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
        if (const auto it = textureGroups.find(set); it != textureGroups.end())
            return it->second;
        std::vector<bind_group_entry> entries;
        for (const texture_slot& slot : library.texture_slots()) {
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
        gd.layout = textureLayout;
        gd.entries = entries;
        gd.name = "textures";
        const bind_group_handle group = device->create_bind_group(gd);
        textureGroups.emplace(set, group);
        return group;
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
        if (frameOpen && bytes >= (16u << 10) && FrameSlot() < rings.size() &&
            !freshBuffers.contains(buffer.value)) {
            const RingSlice slice = Ring(bytes, std::max<uint64_t>(256, Caps().limits.copy_offset_alignment));
            if (slice.data) {
                bufferWrites.push_back({buffer, resting, byteOffset, bytes, slice.offset, slice.buffer});
                return slice.data;
            }
        }
        const uint64_t at = AlignUp(pendingBytes.size(), 16);
        pendingBytes.resize(at + bytes);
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
        const texture_desc* td = device->get_desc(texture);
        if (!td || !width || !height)
            return;
        const uint32_t packed = width * FormatBytes(td->format);
        const uint32_t srcPitch = rowBytes ? rowBytes : packed;
        const uint32_t pitch = static_cast<uint32_t>(AlignUp(packed, Caps().limits.copy_row_pitch_alignment));
        const uint32_t stripRows = std::max<uint32_t>(1, static_cast<uint32_t>((16ull << 20) / std::max<uint32_t>(1, pitch)));
        for (uint32_t first = 0; first < height; first += stripRows) {
            const uint32_t rows = std::min(stripRows, height - first);
            const uint64_t at =
                AlignUp(pendingBytes.size(), std::max<uint64_t>(16, Caps().limits.copy_offset_alignment));
            pendingBytes.resize(at + static_cast<uint64_t>(pitch) * rows);
            for (uint32_t row = 0; row < rows; row++)
                std::memcpy(&pendingBytes[at + static_cast<uint64_t>(row) * pitch],
                            static_cast<const uint8_t*>(data) + static_cast<uint64_t>(first + row) * srcPitch,
                            packed);
            imageWrites.push_back({texture, mip, layer, x, y + first, width, rows, at, pitch});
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
            if (from == t.to) continue;
            if (count == barriers.size() || std::any_of(barriers.begin(), barriers.begin() + count,
                [&](const texture_barrier& b) { return b.texture == t.texture; })) flush();
            texture_barrier b{};
            b.texture = t.texture; b.before = from; b.after = t.to;
            barriers[count++] = b;
            it->second = t.to;
        }
        flush();
    }

    // Exclusive staging storage is separate from the graphics ring: queue ownership
    // never changes for a mapped upload buffer used by both graphics and copy.
    // Only explicitly marked, never-used destinations may enter this path.
    void Gpu::FlushFreshUploads(command_list& list) {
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
        for (const auto& w : bufferWrites)
            if (freshBuffers.contains(w.buffer.value)) order.push_back(&w);
        std::sort(order.begin(), order.end(), [](const auto* a, const auto* b) {
            return a->buffer.value < b->buffer.value || (a->buffer == b->buffer && a->offset < b->offset);
        });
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
        auto* acquire = device->acquire_command_list(queue_type::graphics);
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
            const Group* group;
            const Copy* copies;
            buffer_handle source;
        };
        const auto recordGroup = [](command_list& cmd, void* context) noexcept {
            const auto& task = *static_cast<const Task*>(context);
            const auto& g = *task.group;
            cmd.barrier(g.before);
            submission::CopyRange merged{};
            const auto emit = [&] {
                if (merged.bytes) cmd.copy_buffer(merged.dst, merged.dstOffset, merged.src, merged.srcOffset, merged.bytes);
            };
            for (size_t i = g.first; i < g.end; ++i) {
                const auto& c = task.copies[i];
                const submission::CopyRange next{c.write->buffer, task.source, c.write->offset, c.source, c.write->bytes};
                if (!submission::MergeCopy(merged, next)) { emit(); merged = next; }
            }
            emit();
            cmd.barrier(g.after);
        };
        std::span<command_list* const> lists;
        command_list* serial = nullptr;
        // DX12 tracks resource states at recording time. Keep that path serial.
        // Vulkan lists touch disjoint destinations and only read the shared staging allocation.
        if (settings.parallelUploads && Api() == api::vulkan && groups.size() >= 4 && copies.size() >= 32) {
            if (!uploadRecorder) uploadRecorder = std::make_unique<parallel_recorder>(4);
            static thread_local std::vector<Task> tasks;
            static thread_local std::vector<recording_job> jobs;
            tasks.resize(groups.size()); jobs.resize(groups.size());
            for (size_t i = 0; i < groups.size(); ++i) {
                tasks[i] = {&groups[i], copies.data(), slot.buffer};
                jobs[i] = {recordGroup, &tasks[i]};
            }
            lists = uploadRecorder->record(*device, queue_type::copy, jobs, true);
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
        device->submit(queue_type::copy, submit_desc{lists, {}, std::span(&completion, 1)});
        device->submit(queue_type::graphics, submit_desc{std::span<command_list* const>(&acquire, 1), std::span(&completion, 1), {}});
        slot.used = needed;
        for (const auto& g : groups) bufferStates[g.after.buffer.value] = g.after.after;
        std::erase_if(bufferWrites, [&](const BufferWrite& w) {
            const auto it = std::lower_bound(groups.begin(), groups.end(), w.buffer.value,
                [](const Group& g, uint32_t id) { return g.after.buffer.value < id; });
            return it != groups.end() && it->after.buffer == w.buffer;
        });
    }

    void Gpu::Flush(command_list& list) {
        FlushFreshUploads(list);
        freshBuffers.clear(); // A resource can only be fresh before its first flush/use.
        if (bufferWrites.empty() && imageWrites.empty()) {
            pendingBytes.clear();
            return;
        }
        const uint64_t align = std::max<uint64_t>(256, Caps().limits.copy_offset_alignment);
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
                ranges.emplace_back(w.source, w.source + static_cast<uint64_t>(w.rowBytes) * w.height);
            if (!std::ranges::is_sorted(ranges))
                std::ranges::sort(ranges);
            for (const auto& [from, to] : ranges) {
                if (batches.empty() || to - batches.back().begin > kBatchBytes) {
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
                                                 return !stagingFor(w.source, b, o);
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
        list.barrier(texToCopy, toCopy);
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
            if (!submission::MergeCopy(pending, next)) {
                emit();
                pending = next;
            }
        }
        emit();
        for (const ImageWrite& w : imageWrites) {
            conduit::buffer_handle from;
            uint64_t at = 0;
            if (!stagingFor(w.source, from, at))
                continue;
            buffer_texture_copy c;
            c.buffer_offset = at;
            c.buffer_row_pitch = w.rowBytes;
            c.mip = w.mip;
            c.layer = w.layer;
            if (const texture_desc* td = device->get_desc(w.texture); td && td->dim == conduit::texture_dim::tex3d) {
                c.z = w.layer;
                c.layer = 0;
            }
            c.x = w.x;
            c.y = w.y;
            c.width = w.width;
            c.height = w.height;
            list.copy_buffer_to_texture(w.texture, from, std::span<const buffer_texture_copy>(&c, 1));
        }
        list.barrier(texToUse, toUse);
        for (const texture_handle& t : touched)
            textureStates[t.value] = state::shader_read;
        bufferWrites.clear();
        imageWrites.clear();
        pendingBytes.clear();

        const uint64_t retain = std::clamp<uint64_t>(settings.ringChunkBytes * 4, 48ull << 20, 256ull << 20);
        if (pendingBytes.capacity() > retain)
            decltype(pendingBytes)().swap(pendingBytes);
    }
}

namespace perlin::gpu {
    std::vector<std::vector<uint8_t>> Gpu::ReadTextures(std::span<const texture_handle> textures) {
        std::vector<std::vector<uint8_t>> out(textures.size());
        const uint64_t pitchAlign = std::max<uint64_t>(1, Caps().limits.copy_row_pitch_alignment);
        const uint64_t offsetAlign = std::max<uint64_t>(16, Caps().limits.copy_offset_alignment);
        std::vector<uint64_t> at(textures.size(), 0);
        std::vector<uint32_t> pitch(textures.size(), 0);
        uint64_t total = 0;
        for (size_t i = 0; i < textures.size(); i++) {
            const texture_desc* td = textures[i] ? device->get_desc(textures[i]) : nullptr;
            if (!td || td->format != format::rgba8_unorm || !td->width || !td->height)
                continue;
            pitch[i] = static_cast<uint32_t>(AlignUp(static_cast<uint64_t>(td->width) * 4, pitchAlign));
            total = AlignUp(total, offsetAlign);
            at[i] = total;
            total += static_cast<uint64_t>(pitch[i]) * td->height;
        }
        if (!total)
            return out;
        buffer_desc bd;
        bd.size = total;
        bd.usage = buffer_usage::copy_dst;
        bd.memory = memory_class::readback;
        bd.name = "texture snapshot";
        const buffer_handle readback = device->create_buffer(bd);
        if (!readback)
            return out;
        command_list* list = device->acquire_command_list(queue_type::graphics);
        Flush(*list);
        for (size_t i = 0; i < textures.size(); i++) {
            if (!pitch[i])
                continue;
            const texture_desc* td = device->get_desc(textures[i]);
            const state resting = StateOf(textures[i]);
            Transition(*list, textures[i], state::copy_src);
            buffer_texture_copy c;
            c.buffer_offset = at[i];
            c.buffer_row_pitch = pitch[i];
            c.width = td->width;
            c.height = td->height;
            list->copy_texture_to_buffer(readback, textures[i], std::span<const buffer_texture_copy>(&c, 1));
            Transition(*list, textures[i], resting == state::undefined ? state::shader_read : resting);
        }
        FlushRings();
        device->submit(queue_type::graphics, list);
        device->wait_idle();
        device->invalidate(readback, 0, total);
        if (const uint8_t* mapped = device->map(readback))
            for (size_t i = 0; i < textures.size(); i++) {
                if (!pitch[i])
                    continue;
                const texture_desc* td = device->get_desc(textures[i]);
                const size_t row = static_cast<size_t>(td->width) * 4;
                out[i].resize(row * td->height);
                for (uint32_t y = 0; y < td->height; y++)
                    std::memcpy(out[i].data() + row * y, mapped + at[i] + static_cast<uint64_t>(pitch[i]) * y, row);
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
