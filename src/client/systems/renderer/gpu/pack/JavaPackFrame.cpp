#include "client/systems/renderer/gpu/FeedbackPoolPlan.hpp"
#include "client/systems/renderer/gpu/PackTargetPolicy.hpp"
#include "client/systems/renderer/gpu/PackFrameWork.hpp"
#include "client/systems/renderer/gpu/PackEntityPolicy.hpp"
#include "client/systems/renderer/gpu/JavaPack.hpp"
#include "client/systems/javashaders/Biomes.hpp"
#include "util/Log.hpp"

#include "client/systems/javashaders/GlslangBridge.hpp"
#include "client/systems/javashaders/WebGpuTranslator.hpp"
#include "client/systems/javashaders/PackSource.hpp"
#include "client/systems/javashaders/PackTextureUtil.hpp"
#include "client/systems/javashaders/ShaderUsage.hpp"
#include "client/systems/renderer/gpu/JavaProgramCache.hpp"
#include "client/systems/javashaders/GlslTokens.hpp"
#include "client/systems/renderer/gpu/PackConvert.hpp"
#include "client/systems/renderer/gpu/PackSkyMesh.hpp"
#include "util/ThreadPool.hpp"
#include "util/FileIo.hpp"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <limits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <regex>

#include "client/systems/renderer/gpu/pack/ProgramHelpers.hpp"

namespace perlin::gpu {
    using namespace pack_detail;
    namespace {
        glm::mat4 ToMat(const float* m) {
            glm::mat4 out;
            std::memcpy(&out[0][0], m, sizeof(float) * 16);
            return out;
        }
        void FromMat(const glm::mat4& m, float* out) {
            std::memcpy(out, &m[0][0], sizeof(float) * 16);
        }

        void ToGlDepth(const float* in, float* out) {
            std::memcpy(out, in, sizeof(float) * 16);
            for (int c = 0; c < 4; c++)
                out[c * 4 + 2] = 2.0f * in[c * 4 + 2] - in[c * 4 + 3];
        }
    }

    void JavaPack::BuildFrame(const FrameParams& params, const Output& out) {
        (void)out;
        const std::string dimension = instance ? std::string(instance->DimensionToken()) : std::string();
        jshader::FrameTracker::Scene scene;
        scene.nether = dimension == "world-1";
        scene.end = dimension == "world1";
        scene.noSkyLight = noSkyLight;
        scene.atlasWidth = atlasWidth;
        scene.atlasHeight = gridRows * atlasTilePx;
        scene.viewWidth = static_cast<int>(width);
        scene.viewHeight = static_cast<int>(height);
        tracker.Update(params, config, scene, frameState);
        frameState.dynamicCount = params.dynMode ? std::clamp(params.dynCount, 0, 8) : 0;
        std::memcpy(frameState.dynamicLights, params.dynLights, sizeof(frameState.dynamicLights));

        jshader::FrameTracker::ShadowInputs inputs;
        inputs.depthReady = shadowSkipState == 1 && static_cast<bool>(shadowDepth);
        inputs.interval = shadowInterval;
        inputs.frameStamp = static_cast<int>(frameStamp);
        inputs.cacheUsable = shadowCacheOn && shadowCacheValid;
        inputs.cacheAge = shadowCacheAge;
        inputs.cacheMatchesMeshes = meshes.Generation() == shadowCacheGeneration;
        const auto shadow = tracker.UpdateShadows(params, config, frameState, inputs);
        std::memcpy(shadowView, shadow.view, sizeof(shadowView));
        std::memcpy(shadowProjection, shadow.projection, sizeof(shadowProjection));
        std::memcpy(shadowDrawView, shadow.drawView, sizeof(shadowDrawView));
        shadowReuse = shadow.reuse;
        shadowPartial = shadow.partial;
        if (config.shadowEnabled) {
            std::memcpy(frameState.shadowModelView, shadowView, sizeof(shadowView));
            std::memcpy(frameState.shadowProjection, shadowProjection, sizeof(shadowProjection));
        }
        custom.Evaluate(frameState, table);
    }

    jshader::PackDrawState JavaPack::TerrainDraw() const {
        jshader::PackDrawState d;
        std::memcpy(d.modelView, frame.view, sizeof(d.modelView));
        std::memcpy(d.projection, frameState.projection, sizeof(d.projection));
        const glm::mat3 normalMat(ToMat(frame.view));
        std::memcpy(d.normalMatrix, &normalMat[0][0], sizeof(d.normalMatrix));
        const float lm[16] = {1.0f / 256.0f, 0, 0, 0, 0, 1.0f / 256.0f, 0, 0, 0, 0, 1, 0, 1.0f / 32.0f,
                              1.0f / 32.0f,  0, 1};
        std::memcpy(d.textureMatrix1, lm, sizeof(lm));
        for (int i = 0; i < 3; i++)
            d.fogColor[i] = frameState.fogColor[i];
        d.fogColor[3] = 1.0f;
        d.fogStart = frameState.fogStart;
        d.fogEnd = frameState.fogEnd;
        d.fogDensity = frameState.fogDensity;
        d.viewHeight = frameState.viewHeight;
        return d;
    }

    void JavaPack::ClearGeometry() {
        layerIndirect = {}; shadowIndirect = {};
        for (auto& v : layerRuns)
            v.clear();
        for (auto& v : shadowRuns)
            v.clear();
    }

    void JavaPack::GatherGeometry(float camX, float camY, float camZ) {
        layerIndirect = {};
        // Faces turned away from the camera are left out of the main passes, as the plain renderer's culling
        // does; the shadow pass looks from the sun and gathers its own runs.
        static const bool faceCull = !std::getenv("PERLIN_PACK_NO_FACE_CULL");
        const float camera[3] = {camX, camY, camZ};
        for (int l = 0; l < kRenderLayerCount; l++) {
            const RenderLayer layer = static_cast<RenderLayer>(l);
            const bool ordered = layer == RenderLayer::Translucent || layer == RenderLayer::TranslucentCull;
            meshes.CollectRuns(layer, ordered, layerRuns[static_cast<size_t>(l)], faceCull && !ordered ? camera : nullptr);
        }
    }

    void JavaPack::GatherShadowGeometry(float camX, float camZ) {
        shadowIndirect = {};
        for (auto& v : shadowRuns)
            v.clear();
        shadowCulled = shadowKeptChunks = 0;
        if (shadowReuse || !config.shadowEnabled || !config.shadowTerrain)
            return;
        const bool partial = shadowPartial && shadowCacheValid && shadowCacheDepth;
        const float reach = std::max(8.0f, config.shadowDistance) * 1.5f + 24.0f;

        bool haveShadowCull = false;
        std::array<std::array<double, 4>, 4> shadowPlanes{};
        if (config.shadowCulling != "false" && config.shadowCulling != "reversed" && shadowDrawView[15] != 0.0f &&
            shadowProjection[15] != 0.0f) {
            glm::mat4 proj = ToMat(shadowProjection);
            proj[0] *= 0.9f;
            proj[1] *= 0.9f;
            const glm::mat4 clip = proj * ToMat(shadowDrawView);
            // Clip-space +/-X and +/-Y only, exactly as the old corner test.
            // Precompute the four planes once for all chunk bounding boxes.
            for (size_t c = 0; c < 4; ++c) {
                const double w = clip[c][3], x = clip[c][0], y = clip[c][1];
                shadowPlanes[0][c] = w + x;
                shadowPlanes[1][c] = w - x;
                shadowPlanes[2][c] = w + y;
                shadowPlanes[3][c] = w - y;
            }
            haveShadowCull = true;
        }
        const float lightLen = glm::length(tracker.ShadowLightWorld());
        const bool viewCull = config.shadowCulling == "true" && haveViewFrustum && shadowSkipState == 1 && lightLen > 0.5f &&
                              !std::getenv("PERLIN_PACK_NO_SHADOW_CULL");
        const float sweepLen = std::clamp(config.shadowFarPlane - config.shadowNearPlane, 64.0f, 512.0f);
        const glm::vec3 sweep = viewCull ? -tracker.ShadowLightWorld() / lightLen * sweepLen : glm::vec3(0.0f);
        std::array<float, 6> sweptPlaneShift{};
        if (viewCull)
            for (size_t i = 0; i < sweptPlaneShift.size(); ++i) {
                const auto& p = viewFrustum.planes[i];
                sweptPlaneShift[i] = p[0] * sweep.x + p[1] * sweep.y + p[2] * sweep.z;
            }
        const auto castsIntoView = [&](float x0, float y0, float z0, float x1, float y1, float z1) {
            for (size_t i = 0; i < sweptPlaneShift.size(); ++i) {
                const auto& p = viewFrustum.planes[i];
                const float maxDistance = p[0] * (p[0] >= 0 ? x1 : x0) + p[1] * (p[1] >= 0 ? y1 : y0) +
                                  p[2] * (p[2] >= 0 ? z1 : z0) + p[3];
                const float shift = sweptPlaneShift[i];
                if (maxDistance < 0.0f && maxDistance + shift < 0.0f)
                    return false;
            }
            return true;
        };
        for (const auto& entry : meshes.ChunkMap()) {
            const ChunkMeshStore::Chunk& g = entry.second;
            if (g.page < 0)
                continue;
            const float dx = static_cast<float>(g.cx) * static_cast<float>(g.size) +
                             static_cast<float>(g.size) * 0.5f - camX;
            const float dz = static_cast<float>(g.cz) * static_cast<float>(g.size) +
                             static_cast<float>(g.size) * 0.5f - camZ;
            if (dx * dx + dz * dz > reach * reach)
                continue;

            if (haveShadowCull) {
                const float x0 = static_cast<float>(g.cx) * static_cast<float>(g.size),
                            z0 = static_cast<float>(g.cz) * static_cast<float>(g.size);
                const float x1 = x0 + static_cast<float>(g.size), z1 = z0 + static_cast<float>(g.size);
                const std::array<float, 3> lo{x0, g.minY, z0};
                const std::array<float, 3> hi{x1, g.maxY > g.minY ? g.maxY : g.minY + 16.0f, z1};
                if (std::ranges::any_of(shadowPlanes, [&](const auto& plane) { return PackBoxOutside(plane, lo, hi); }))
                    continue;
            }
            bool outOfView = false;
            if (viewCull) {
                const float x0 = static_cast<float>(g.cx) * static_cast<float>(g.size),
                            z0 = static_cast<float>(g.cz) * static_cast<float>(g.size);
                const float top = g.maxY > g.minY ? g.maxY : g.minY + 16.0f;
                outOfView = !castsIntoView(x0, g.minY, z0, x0 + static_cast<float>(g.size), top,
                                           z0 + static_cast<float>(g.size));
            }
            if (outOfView)
                shadowCulled++;
            else
                shadowKeptChunks++;
            for (size_t slot = 0; slot < static_cast<size_t>(kRenderLayerCount); slot++)
                if (g.layerCount[slot] &&
                    !(partial && slot == static_cast<size_t>(RenderLayer::Solid)) &&
                    (config.shadowTranslucent || (slot != static_cast<size_t>(RenderLayer::Translucent) &&
                                                slot != static_cast<size_t>(RenderLayer::TranslucentCull))) &&
                    (!outOfView || (shadowCacheOn && slot == static_cast<size_t>(RenderLayer::Solid))))
                    shadowRuns[slot].push_back(
                        {static_cast<uint32_t>(g.page), g.iOff[slot], g.layerCount[slot]});
        }

        for (auto& runs : shadowRuns) {
            std::ranges::sort(runs, [](const ChunkMeshStore::Run& a, const ChunkMeshStore::Run& b) {
                return a.page != b.page ? a.page < b.page : a.first < b.first;
            });
            size_t out = 0;
            for (size_t i = 0; i < runs.size(); i++) {
                if (out > 0 && runs[out - 1].page == runs[i].page &&
                    runs[out - 1].first + runs[out - 1].count == runs[i].first)
                    runs[out - 1].count += runs[i].count;
                else
                    runs[out++] = runs[i];
            }
            runs.resize(out);
        }
    }

    conduit::texture_handle JavaPack::FeedbackCopy(conduit::command_list& list, conduit::texture_handle src) {
        const conduit::texture_desc* sd = gpu.Dev().get_desc(src);
        if (!sd)
            return {};
        const uint32_t w = sd->width, h = sd->height;
        const conduit::format format = sd->format;
        const size_t slot = FindFeedbackSlot(std::span<const Feedback>(feedback), passSerial,
            [&](const Feedback& f) { return f.width == w && f.height == h && f.format == format; },
            [&](const Feedback& f) { return f.source == src; });
        if (slot == feedback.size()) {
            const bool isDepth = format == conduit::format::d32_float;
            auto tex = MakeTexture(w, h, format,
                (isDepth ? conduit::texture_usage::depth_target : conduit::texture_usage::color_target) |
                conduit::texture_usage::sampled | conduit::texture_usage::copy_dst, "pack feedback copy");
            if (!tex) return {};
            feedback.push_back({tex, {}, ~0ull, w, h, format});
        }
        Feedback& f = feedback[slot];
        if (f.serial != passSerial) {
            gpu.Transition(list, src, conduit::state::copy_src);
            gpu.Transition(list, f.tex, conduit::state::copy_dst);
            conduit::texture_copy c;
            c.width = w;
            c.height = h;
            list.copy_texture(f.tex, src, std::span<const conduit::texture_copy>(&c, 1));
            gpu.Transition(list, f.tex, conduit::state::shader_read);
            f.serial = passSerial;
            f.source = src;
            statCopies++;
            if (trace)
                std::fprintf(stderr, "[jshader] feedback copy %ux%u fmt %d\n", w, h, static_cast<int>(format));
        }
        return f.tex;
    }

    void JavaPack::BeginPass(conduit::command_list& list, const std::vector<conduit::texture_handle>& colors,
                             conduit::texture_handle depthTex, uint32_t w, uint32_t h, bool clearDepth,
                             const std::vector<std::array<float, 4>>* clears, const char* passName,
                             bool overwrite) {
        passSerial++;
        statPasses++;
        conduit::rendering_desc rd;
        rd.color_count = static_cast<uint32_t>(colors.size());
        std::array<Gpu::TextureTransition, conduit::max_color_targets + 1> transitions{};
        size_t transitionCount = 0;
        for (size_t i = 0; i < colors.size(); i++) {
            transitions[transitionCount++] = {colors[i], conduit::state::color_target};
            rd.colors[i].texture = colors[i];
            const bool clear = clears && i < clears->size() && (*clears)[i][0] > -1e20f;
            rd.colors[i].load = clear ? conduit::load_op::clear : overwrite ? conduit::load_op::dont_care : conduit::load_op::load;
            rd.colors[i].store = conduit::store_op::store;
            if (clear)
                rd.colors[i].clear = (*clears)[i];
        }
        if (depthTex) {
            transitions[transitionCount++] = {depthTex, conduit::state::depth_write};
            rd.depth.texture = depthTex;
            rd.depth.load = clearDepth ? conduit::load_op::clear : conduit::load_op::load;
            rd.depth.store = conduit::store_op::store;
            rd.depth.clear_depth = 1.0f;
        }
        rd.name = passName;
        gpu.TransitionBatch(list, std::span(transitions.data(), transitionCount));
        list.begin_rendering(rd);
        list.set_viewport({0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h), 0.0f, 1.0f});
        list.set_scissor({0, 0, w, h});
    }

    void JavaPack::ClearBuffers(conduit::command_list& list, const FrameParams& params) {

        struct Target {
            conduit::texture_handle tex;
            std::array<float, 4> color;
            uint32_t w, h;
        };
        static thread_local std::vector<Target> targets;
        targets.clear();
        targets.reserve(jshader::kMaxColorTex * 2);
        for (int i = 0; i < jshader::kMaxColorTex; i++) {
            Buffer& b = bufs[static_cast<size_t>(i)];
            if (!b.used)
                continue;
            const jshader::BufferSetup& cfg = config.color[static_cast<size_t>(i)];
            std::array<float, 4> c = {cfg.clearColor[0], cfg.clearColor[1], cfg.clearColor[2],
                                      cfg.clearColor[3]};
            if (i == 0 && instance->GetDirectives().Text("colortex0ClearColor").empty() &&
                instance->GetDirectives().Text("gcolorClearColor").empty())
                c = {params.fogColor[0], params.fogColor[1], params.fogColor[2], 1.0f};
            if (i == 1 && instance->GetDirectives().Text("colortex1ClearColor").empty() &&
                instance->GetDirectives().Text("gdepthClearColor").empty())
                c = {1.0f, 1.0f, 1.0f, 1.0f};
            for (int k = 0; k < 2; k++) {
                const conduit::texture_handle t = b.tex[k];
                if (!t)
                    continue;

                const bool clear = PackNeedsClear(cfg.clear, gpu.StateOf(t) == conduit::state::undefined);
                // A load/store-only render pass cannot change a persistent image.
                // Keep both ping-pong images intact and avoid redundant attachment transitions.
                if (clear)
                    targets.push_back({t, c, b.w, b.h});
            }
        }

        bool depthCleared = false;
        static thread_local std::vector<conduit::texture_handle> tex;
        static thread_local std::vector<std::array<float, 4>> clears;
        tex.reserve(conduit::max_color_targets);
        clears.reserve(conduit::max_color_targets);
        while (!targets.empty()) {
            const uint32_t w = targets.front().w, h = targets.front().h;
            tex.clear();
            clears.clear();
            const uint32_t batchLimit = gpu.Api() == conduit::api::webgpu
                ? std::max(1u, std::min(gpu.Caps().limits.max_color_targets,
                    gpu.Caps().limits.max_color_attachment_bytes_per_sample / 16u))
                : conduit::max_color_targets;
            for (auto it = targets.begin(); it != targets.end() && tex.size() < batchLimit;) {
                if (it->w == w && it->h == h) {
                    tex.push_back(it->tex);
                    clears.push_back(it->color);
                    it = targets.erase(it);
                } else {
                    ++it;
                }
            }
            const bool withDepth = !depthCleared && w == width && h == height;
            depthCleared = depthCleared || withDepth;
            BeginPass(list, tex, withDepth ? depth[0] : conduit::texture_handle{}, w, h, withDepth, &clears,
                      "pack clear");
            list.end_rendering();
        }
        if (!depthCleared) {
            BeginPass(list, {}, depth[0], width, height, true, nullptr, "pack depth clear");
            list.end_rendering();
        }
    }

    bool JavaPack::DrawLayers(conduit::command_list& list, const char* programName,
                              const std::vector<RenderLayer>& layers, bool translucent, bool shadow,
                              int stage, float alphaRef) {
        bool any = false;
        if (trace)
            std::fprintf(stderr, "[jshader] draw %s shadow=%d runs: solid %zu cutout %zu translucent %zu\n",
                         programName, shadow ? 1 : 0, layerRuns[0].size(), layerRuns[1].size(),
                         layerRuns[2].size());
        for (RenderLayer layer : layers) {
            const auto& list2 =
                shadow ? shadowRuns[static_cast<size_t>(layer)] : layerRuns[static_cast<size_t>(layer)];
            any = any || !list2.empty();
        }
        if (!any)
            return true;
        Program* p = GetProgram(programName, false, nullptr, nullptr, conduit::format::unknown,
                                AlphaFor(programName, alphaRef));
        if (!p)
            return false;

        std::vector<conduit::texture_handle> colors;
        conduit::texture_handle depthTarget;
        uint32_t w = width, h = height;
        PipeState st;
        if (shadow) {
            for (auto i : shadowColor)
                if (i)
                    colors.push_back(i);
            depthTarget = shadowDepth;
            w = h = static_cast<uint32_t>(config.shadowMapResolution);
        } else {
            for (int idx : p->attachments) {
                if (idx < 0 || idx >= jshader::kMaxColorTex)
                    idx = 0;
                Buffer& b = bufs[static_cast<size_t>(idx)];
                if (!b.used)
                    b.used = true;
                colors.push_back(b.tex[b.cur] ? b.tex[b.cur] : bufs[0].tex[bufs[0].cur]);
            }
            depthTarget = depth[0];
        }
        if (colors.empty() && !shadow)
            return true;
        std::vector<conduit::texture_handle> attached = colors;
        attached.push_back(depthTarget);
        const conduit::bind_group_handle textures = Textures(list, *p, attached);
        if (!textures)
            return false;
        st.colorCount = static_cast<uint32_t>(colors.size());
        for (size_t i = 0; i < colors.size(); i++) {
            const conduit::texture_desc* td = gpu.Dev().get_desc(colors[i]);
            st.colors[i] = td ? td->format : conduit::format::rgba8_unorm;
        }
        st.depth = conduit::format::d32_float;
        st.depthTest = true;
        st.depthWrite = true;
        st.depthOp = conduit::compare_op::less_equal;
        const jshader::ProgramConfig* pc = BlendConfigFor(programName);

        jshader::PackDrawState draw = TerrainDraw();
        draw.chunked = true;
        std::memcpy(draw.chunkBase, shadow ? frameState.shadowModelView : frameState.modelView, sizeof(draw.chunkBase));
        if (shadow) {
            std::memcpy(draw.modelView, shadowDrawView, sizeof(draw.modelView));
            std::memcpy(draw.projection, shadowProjection, sizeof(draw.projection));
            for (int c = 0; c < 3; c++)
                for (int r = 0; r < 3; r++)
                    draw.normalMatrix[c * 3 + r] = shadowDrawView[c * 4 + r];
        }
        draw.renderStage = stage;

        const bool prepassed = !shadow && !translucent && layers.size() == 1 && layers[0] == RenderLayer::Solid &&
                               DepthPrepass(list, *p, draw, textures, depthTarget, w, h);
        BeginPass(list, colors, depthTarget, w, h, false, nullptr, shadow ? "pack shadow" : "pack scene");
        if (!BindUniforms(list, *p, draw)) {
            list.end_rendering();
            return false;
        }
        list.set_bind_group(1, textures);
        BindStorage(list, *p);
        for (RenderLayer layer : layers) {
            const auto& runList =
                shadow ? shadowRuns[static_cast<size_t>(layer)] : layerRuns[static_cast<size_t>(layer)];
            if (runList.empty())
                continue;
            PipeState ls = st;
            ls.cull = !shadow && ((layer == RenderLayer::Solid && config.backFaceSolid) ||
                                  (layer == RenderLayer::CutoutCull && config.backFaceCutout) ||
                                  (layer == RenderLayer::TranslucentCull && config.backFaceTranslucent));
            const bool blendLayer = !shadow && translucent;
            ls.blend = blendLayer;
            ls.depthWrite = !prepassed;
            if (blendLayer) {
                ls.src = conduit::blend_factor::src_alpha;
                ls.dst = conduit::blend_factor::inv_src_alpha;
                ls.srcA = conduit::blend_factor::one;
                ls.dstA = conduit::blend_factor::inv_src_alpha;
            }
            if (!shadow && pc && pc->blend.set) {
                ls.blend = !pc->blend.off;
                if (ls.blend) {
                    ls.src = GlFactor(pc->blend.src);
                    ls.dst = GlFactor(pc->blend.dst);
                    ls.srcA = GlFactor(pc->blend.srcA);
                    ls.dstA = GlFactor(pc->blend.dstA);
                }
            }
            const conduit::pipeline_handle pipe = PipelineFor(*p, ls);
            if (!pipe) {
                Log("jshader", "{}: pipeline creation failed", programName);
                continue;
            }
            list.set_pipeline(pipe);
            DrawRunList(list, runList, layer);
        }
        list.end_rendering();
        if (p->imageMask || !config.bufferObjects.empty())
            StorageBarrier(list, *p);
        return true;
    }

    void JavaPack::DrawRunList(conduit::command_list& list, const std::vector<ChunkMeshStore::Run>& runList, RenderLayer layer) {
        static const bool noMulti = std::getenv("PERLIN_NO_MDI") != nullptr;
        const bool multi = !noMulti && gpu.Caps().features.multi_draw_indirect;
        const uint32_t instanceCount =
            static_cast<uint32_t>(std::clamp(static_cast<int>(instance->GetDirectives().Number("countInstances", 1)), 1, 64));
        const size_t layerIndex = static_cast<size_t>(layer);
        auto* cache = &runList == &layerRuns[layerIndex] ? &layerIndirect[layerIndex] :
                      &runList == &shadowRuns[layerIndex] ? &shadowIndirect[layerIndex] : nullptr;
        // The vectors remain immutable until GatherGeometry/ClearGeometry. Keep
        // the exact original per-page draw-ID boundaries, even for shader packs.
        RingSlice all;
        constexpr uint64_t stride = sizeof(conduit::draw_indexed_indirect_command);
        if (multi && cache && runList.size() > 1 && runList.size() <= UINT32_MAX &&
            std::adjacent_find(runList.begin(), runList.end(), [](const auto& a, const auto& b) { return a.page == b.page; }) != runList.end() &&
            runList.size() <= gpu.Caps().limits.max_buffer_size / stride) {
            const auto frame = gpu.FrameNumber();
            if (cache->frame == frame && cache->instances == instanceCount) all = cache->slice;
            else {
                all = gpu.Ring(runList.size() * stride, 16);
                if (all.data) {
                    auto* cmds = reinterpret_cast<conduit::draw_indexed_indirect_command*>(all.data);
                    for (size_t k = 0; k < runList.size(); ++k)
                        cmds[k] = {runList[k].count, instanceCount, runList[k].first, 0, 0};
                    *cache = {frame, instanceCount, all};
                }
            }
        }
        // A new call may follow a different pipeline/pass, so only cache
        // buffer bindings within this invocation.
        conduit::buffer_handle boundVb{};
        conduit::buffer_handle boundIb{};
        for (size_t i = 0; i < runList.size();) {
            size_t j = i + 1;
            while (j < runList.size() && runList[j].page == runList[i].page)
                j++;
            const conduit::buffer_handle vb = meshes.Extension(runList[i].page);
            const conduit::buffer_handle ib = meshes.Indices(runList[i].page, layer);
            if (!vb || !ib) {
                i = j;
                continue;
            }
            if (vb != boundVb) {
                list.set_vertex_buffer(0, vb);
                boundVb = vb;
            }
            if (ib != boundIb) {
                list.set_index_buffer(ib, conduit::index_type::u32);
                boundIb = ib;
            }
            const size_t n = j - i;
            if (all.data && n > 1) {
                list.draw_indexed_indirect(all.buffer, all.offset + i * stride, static_cast<uint32_t>(n),
                                           sizeof(conduit::draw_indexed_indirect_command));
                i = j;
                continue;
            }
            RingSlice slice;
            if (multi && n > 1)
                slice = gpu.Ring(n * sizeof(conduit::draw_indexed_indirect_command), 16);
            if (slice.data) {
                auto* cmds = reinterpret_cast<conduit::draw_indexed_indirect_command*>(slice.data);
                for (size_t k = 0; k < n; k++)
                    cmds[k] = {runList[i + k].count, instanceCount, runList[i + k].first, 0, 0};
                list.draw_indexed_indirect(slice.buffer, slice.offset, static_cast<uint32_t>(n),
                                         sizeof(conduit::draw_indexed_indirect_command));
            } else {
                for (size_t k = i; k < j; k++)
                    list.draw_indexed(runList[k].count, instanceCount, runList[k].first, 0, 0);
            }
            i = j;
        }
    }

    bool JavaPack::EnsureShadowCache() {
        if (shadowCacheDepth)
            return true;
        const conduit::texture_desc* dd = gpu.Dev().get_desc(shadowDepth);
        if (!dd)
            return false;
        constexpr conduit::texture_usage kCopy = conduit::texture_usage::copy_src | conduit::texture_usage::copy_dst |
                                            conduit::texture_usage::sampled;
        shadowCacheDepth = MakeTexture(dd->width, dd->height, dd->format, kCopy | conduit::texture_usage::depth_target,
                                       "pack shadow cache");
        for (int i = 0; i < 2; i++)
            if (shadowColor[i])
                if (const conduit::texture_desc* cd = gpu.Dev().get_desc(shadowColor[i]))
                    shadowCacheColor[i] = MakeTexture(cd->width, cd->height, cd->format,
                                                      kCopy | conduit::texture_usage::color_target, "pack shadow cache");
        if (!shadowCacheDepth || (shadowColor[0] && !shadowCacheColor[0]) ||
            (shadowColor[1] && !shadowCacheColor[1])) {
            shadowCacheOn = false;
            return false;
        }
        return true;
    }

    bool JavaPack::DepthPrepass(conduit::command_list& list, Program& p, const jshader::PackDrawState& draw,
                                conduit::bind_group_handle textures, conduit::texture_handle depthTarget, uint32_t w,
                                uint32_t h) {
        if (prepassState < 0) {
            prepassState = 0;
            if (std::getenv("PERLIN_PACK_PREPASS") && !p.imageMask && config.bufferObjects.empty() &&
                p.source && !p.source->fragment.text.contains("gl_FragDepth") &&
                !p.source->vertex.text.contains("imageStore"))
                prepassState = 1;
        }
        if (prepassState != 1)
            return false;
        static const jshader::ExpandedSource vs = MakeSource(kFullscreenVertex), fs = MakeSource(kEmptyFragment);
        Program* empty = GetProgram("builtin_depth_only", false, &vs, &fs);
        if (!empty || !empty->fs)
            return false;
        const auto& runList = layerRuns[static_cast<size_t>(RenderLayer::Solid)];
        if (runList.empty())
            return false;
        PipeState ps;
        ps.colorCount = 0;
        ps.depth = conduit::format::d32_float;
        ps.depthTest = true;
        ps.depthWrite = true;
        ps.depthOp = conduit::compare_op::less_equal;
        ps.cull = true;
        ps.mask = conduit::color_mask::none;
        fragmentOverride = empty->fs;
        const conduit::pipeline_handle pipe = PipelineFor(p, ps);
        fragmentOverride = {};
        if (!pipe)
            return false;
        BeginPass(list, {}, depthTarget, w, h, false, nullptr, "pack depth prepass");
        if (!BindUniforms(list, p, draw)) {
            list.end_rendering();
            return false;
        }
        list.set_bind_group(1, textures);
        BindStorage(list, p);
        list.set_pipeline(pipe);
        DrawRunList(list, runList, RenderLayer::Solid);
        list.end_rendering();
        return true;
    }

    void JavaPack::DrawShadows(conduit::command_list& list) {
        if (!config.shadowEnabled || !shadowDepth)
            return;

        const bool partial = shadowPartial && shadowCacheValid && shadowCacheDepth;
        if (partial) {
            GpuMark(list, "shadow cached");
            CopyDepth(list, shadowCacheDepth, shadowDepth);
            for (int i = 0; i < 2; i++)
                if (shadowColor[i] && shadowCacheColor[i])
                    CopyDepth(list, shadowCacheColor[i], shadowColor[i]);
            shadowCacheAge++;
        } else {
            std::vector<conduit::texture_handle> colors;
            std::vector<std::array<float, 4>> clears;
            for (int i = 0; i < 2; i++)
                if (shadowColor[i] && (config.shadowColorClear[i] || !shadowCleared)) {
                    colors.push_back(shadowColor[i]);
                    clears.push_back({config.shadowColorClearColor[i][0], config.shadowColorClearColor[i][1],
                                      config.shadowColorClearColor[i][2],
                                      config.shadowColorClearColor[i][3]});
                }
            const uint32_t res = static_cast<uint32_t>(config.shadowMapResolution);
            BeginPass(list, colors, shadowDepth, res, res, true, &clears, "pack shadow clear");
            list.end_rendering();
            shadowCleared = true;
        }
        using K = ExternalDraw::Kind;
        if (config.shadowTerrain && !partial) {
            GpuMark(list, "shadow solid");
            DrawLayers(list, "shadow_solid", {RenderLayer::Solid}, false, true, 8, -1.0f);
        }
        if (!partial && shadowCacheOn && shadowSkipState == 1 && EnsureShadowCache()) {
            CopyDepth(list, shadowDepth, shadowCacheDepth);
            for (int i = 0; i < 2; i++)
                if (shadowColor[i] && shadowCacheColor[i])
                    CopyDepth(list, shadowColor[i], shadowCacheColor[i]);
            shadowCacheValid = true;
            shadowCacheGeneration = meshes.Generation();
            shadowCacheAge = 0;
        }
        if (config.shadowTerrain) {
            GpuMark(list, "shadow cutout");
            DrawLayers(list, "shadow_cutout", {RenderLayer::Cutout, RenderLayer::CutoutCull}, false, true, 10,
                       0.5f);
        }
        GpuMark(list, "shadow entities");
        DrawExternal(list, {K::Entity, K::EntityTranslucent, K::Lightning}, true);
        DrawExternal(list, {K::Block}, true);
        GpuMark(list, "shadow copy");
        if (shadowDepthNoTranslucents)
            CopyDepth(list, shadowDepth, shadowDepthNoTranslucents);
        GpuMark(list, "shadow water");
        if (config.shadowTerrain && config.shadowTranslucent)
            DrawLayers(list, "shadow_water", {RenderLayer::Translucent, RenderLayer::TranslucentCull}, false,
                       true, 17, -1.0f);
    }

    void JavaPack::BuildVertices(const UiVertex* v, size_t vertexCount, const uint32_t* idx,
                                 size_t indexCount, const float model[16], int blockLight, int skyLight,
                                 std::vector<uint8_t>& out, const int8_t* vertexLight,
                                 const float* faceToward, bool noSkyLight) {
        const glm::mat4 m = glm::make_mat4(model);
        const glm::mat3 nm = glm::mat3(m);

        enum class NormalMode { Reversed, Winding, Centre };
        static const NormalMode normalMode = [] {
            const char* setting = std::getenv("PERLIN_PACK_NORMALS");
            if (setting && std::strcmp(setting, "centre") == 0)
                return NormalMode::Centre;
            if (setting && std::strcmp(setting, "winding") == 0)
                return NormalMode::Winding;
            return NormalMode::Reversed;
        }();
        const bool useCentre = !faceToward && normalMode == NormalMode::Centre;
        const bool reverseWinding = ReversePackWinding(glm::determinant(nm));

        static thread_local std::vector<glm::vec3> world;
        world.resize(vertexCount);
        glm::vec3 centre(0.0f);
        for (size_t i = 0; i < vertexCount; i++) {
            world[i] = glm::vec3(m * glm::vec4(v[i].x, v[i].y, v[i].z, 1.0f));
            if (useCentre)
                centre += world[i];
        }
        if (useCentre && vertexCount)
            centre /= static_cast<float>(vertexCount);
        const size_t tris = indexCount / 3;
        out.resize(tris * 3 * kPackVertexBytes);
        const float light[2] = {static_cast<float>(std::clamp(blockLight, 0, 15) * 16),
                                static_cast<float>(std::clamp(skyLight, 0, 15) * 16)};
        const float entity[2] = {-1.0f, 0.0f};
        size_t written = 0;
        for (size_t t = 0; t < tris; t++) {
            const uint32_t i0 = idx[t * 3], i1 = idx[t * 3 + 1], i2 = idx[t * 3 + 2];
            if (i0 >= vertexCount || i1 >= vertexCount || i2 >= vertexCount)
                continue;
            const UiVertex* tv[3] = {&v[i0], &v[i1], &v[i2]};
            const glm::vec3 p[3] = {world[i0], world[i1], world[i2]};
            glm::vec3 n = glm::cross(p[1] - p[0], p[2] - p[0]);
            const float len = glm::length(n);
            if (len < 1e-10f)
                n = glm::normalize(nm * glm::vec3(0, 1, 0));
            else
                n /= len;
            if (faceToward) {
                if (glm::dot(n, glm::vec3(faceToward[0], faceToward[1], faceToward[2]) - p[0]) < 0.0f)
                    n = -n;
            } else if ((normalMode == NormalMode::Reversed && reverseWinding) ||
                       (useCentre && glm::dot(n, (p[0] + p[1] + p[2]) / 3.0f - centre) < 0.0f)) {
                // Clockwise local winding is inverted by a reflected model (e.g. player Z mirror).
                n = -n;
            }
            const glm::vec2 uv0(tv[0]->u, tv[0]->v), uv1(tv[1]->u, tv[1]->v), uv2(tv[2]->u, tv[2]->v);
            const glm::vec3 e1 = p[1] - p[0], e2 = p[2] - p[0];
            const glm::vec2 d1 = uv1 - uv0, d2 = uv2 - uv0;
            const float det = d1.x * d2.y - d2.x * d1.y;
            glm::vec3 tangent = std::fabs(det) > 1e-10f ? (e1 * d2.y - e2 * d1.y) / det : e1;
            // Orthogonalize the tangent and carry the UV handedness through
            // mirrored skin/armor UVs. A constant +1 breaks normal-mapped faces.
            tangent -= n * glm::dot(n, tangent);
            if (glm::dot(tangent, tangent) < 1e-12f)
                tangent = glm::cross(std::fabs(n.y) < 0.9f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0), n);
            tangent = glm::normalize(tangent);
            const glm::vec3 bitangent = std::fabs(det) > 1e-10f ? (e2 * d1.x - e1 * d2.x) / det : glm::cross(n, tangent);
            const float handedness = PackTangentSign(glm::dot(glm::cross(n, tangent), bitangent));
            const float mid[2] = {(uv0.x + uv1.x + uv2.x) / 3.0f, (uv0.y + uv1.y + uv2.y) / 3.0f};
            const uint16_t normal[4] = {ToHalf(n.x), ToHalf(n.y), ToHalf(n.z), 0};
            const uint16_t tang[4] = {ToHalf(tangent.x), ToHalf(tangent.y), ToHalf(tangent.z), ToHalf(handedness)};
            const uint16_t midBlock[4] = {0, 0, 0, 0};
            const uint32_t tri[3] = {i0, i1, i2};
            for (int k = 0; k < 3; k++) {
                uint8_t* o = out.data() + written * kPackVertexBytes;
                const float pos[3] = {p[k].x, p[k].y, p[k].z};
                const float uv[2] = {tv[k]->u, tv[k]->v};
                std::memcpy(o + kPos, pos, 12);
                std::memcpy(o + kColor, &tv[k]->abgr, 4);
                std::memcpy(o + kUv, uv, 8);
                float vl[2] = {light[0], light[1]};
                if (vertexLight) {
                    const int8_t b = vertexLight[tri[k] * 2], s = vertexLight[tri[k] * 2 + 1];
                    if (b >= 0)
                        vl[0] = static_cast<float>(std::min<int>(b, 15) * 16);
                    if (s >= 0)
                        vl[1] = static_cast<float>(std::min<int>(s, 15) * 16);
                }
                if (noSkyLight)
                    vl[1] = 0.0f;
                std::memcpy(o + kLight, vl, 8);
                std::memcpy(o + kNormal, normal, 8);
                std::memcpy(o + kEntity, entity, 8);
                std::memcpy(o + kMid, mid, 8);
                std::memcpy(o + kMidBlock, midBlock, 8);
                std::memcpy(o + kTangent, tang, 8);
                written++;
            }
        }
        out.resize(written * kPackVertexBytes);
    }

    void JavaPack::DrawExternal(conduit::command_list& list, std::initializer_list<ExternalDraw::Kind> kinds,
                                bool shadowPass) {
        using K = ExternalDraw::Kind;
        static thread_local std::vector<const ExternalDraw*> draws;
        struct Ready {
            Program* program = nullptr;
            conduit::bind_group_handle textures;
            conduit::pipeline_handle pipe;
            gpu::RingSlice slice;
            uint32_t count = 0;
            const std::vector<std::pair<uint32_t, uint32_t>>* ranges = nullptr;
            jshader::PackDrawState state;
        };
        static thread_local std::vector<Ready> ready;
        // Only called on the owning renderer thread, never recursively. No GPU
        // resources are owned by these vectors; discard their references on exit.
        draws.clear(); ready.clear();
        for (const K kind : kinds) {
            draws.clear();
            const auto& bucket = externalByKind[static_cast<size_t>(kind)];
            draws.reserve(bucket.size());
            for (size_t index : bucket) {
                const ExternalDraw& d = queued[index];
                if (shadowPass) {
                    if (!d.castsShadow)
                        continue;
                    if (kind == K::Block ? !config.shadowBlockEntities
                                         : !(frame.shadowEntities &&
                                             (config.shadowEntities || (d.player && config.shadowPlayer))))
                        continue;
                } else if (d.shadowOnly) {
                    continue;
                }
                draws.push_back(&d);
            }
            if (draws.empty())
                continue;
            const bool hand = kind == K::Hand || kind == K::HandTranslucent || kind == K::HandGlint;
            const char* programName = nullptr;
            if (shadowPass)
                programName = kind == K::Block       ? "shadow_block"
                              : kind == K::Lightning ? "shadow_lightning"
                                                     : "shadow_entities";
            else
                switch (kind) {
                case K::Entity:
                    programName = "gbuffers_entities";
                    break;
                case K::EntityTranslucent:
                    programName = "gbuffers_entities_translucent";
                    break;
                case K::Eyes:
                    programName = "gbuffers_spidereyes";
                    break;
                case K::Hand:
                    programName = "gbuffers_hand";
                    break;
                case K::HandTranslucent:
                    programName = "gbuffers_hand_water";
                    break;
                case K::Particle:
                    programName = "gbuffers_particles";
                    break;
                case K::ParticleTranslucent:
                    programName = "gbuffers_particles_translucent";
                    break;
                case K::Weather:
                    programName = "gbuffers_weather";
                    break;
                case K::Cracks:
                    programName = "gbuffers_damagedblock";
                    break;
                case K::Block:
                    programName = "gbuffers_block";
                    break;
                case K::BlockTranslucent:
                    programName = "gbuffers_block_translucent";
                    break;
                case K::Glint:
                case K::HandGlint:
                    programName = "gbuffers_armor_glint";
                    break;
                case K::Clouds:
                    programName = "gbuffers_clouds";
                    break;
                case K::Lightning:
                    programName = "gbuffers_lightning";
                    break;
                case K::Line:
                    programName = "gbuffers_line";
                    break;
                case K::Glowing:
                    programName = "gbuffers_entities_glowing";
                    break;
                }

            int stage = 11;
            switch (kind) {
            case K::Hand:
            case K::HandGlint:
                stage = 16;
                break;
            case K::HandTranslucent:
                stage = 23;
                break;
            case K::Particle:
            case K::ParticleTranslucent:
                stage = 19;
                break;
            case K::Weather:
                stage = 21;
                break;
            case K::Cracks:
                stage = 13;
                break;
            case K::Block:
            case K::BlockTranslucent:
                stage = 12;
                break;
            case K::Clouds:
                stage = 20;
                break;
            case K::Line:
                stage = 14;
                break;
            default:
                stage = 11;
                break;
            }

            Program* base = nullptr;
            for (const ExternalDraw* d : draws) {
                base = GetProgram(programName, false, nullptr, nullptr, conduit::format::unknown,
                                  AlphaFor(programName, shadowPass ? 0.1f : d->alphaRef));
                if (base)
                    break;
            }
            if (!base) {
                if (shadowPass && loggedMissing.insert(std::string("shadow-program:") + programName).second)
                    Log("jshader", "{}: no program for the shadow pass, {} shadow draws skipped", programName,
                        draws.size());
                continue;
            }
            std::vector<conduit::texture_handle> colors;
            conduit::texture_handle depthTarget;
            uint32_t w = width, h = height;
            if (shadowPass) {
                for (auto t : shadowColor)
                    if (t)
                        colors.push_back(t);
                depthTarget = shadowDepth;
                w = h = static_cast<uint32_t>(config.shadowMapResolution);
            } else {
                for (int idx : base->attachments) {
                    if (idx < 0 || idx >= jshader::kMaxColorTex)
                        idx = 0;
                    Buffer& b = bufs[static_cast<size_t>(idx)];
                    b.used = true;
                    colors.push_back(b.tex[b.cur] ? b.tex[b.cur] : bufs[0].tex[bufs[0].cur]);
                }
                depthTarget = depth[0];
            }
            if (!depthTarget || (colors.empty() && !shadowPass)) {
                if (shadowPass && loggedMissing.insert("shadow-target").second)
                    Log("jshader", "entity shadows: the shadow map has no depth target");
                continue;
            }
            std::vector<conduit::texture_handle> attached = colors;
            attached.push_back(depthTarget);
            const jshader::ProgramConfig* pc = BlendConfigFor(programName);

            ready.clear();
            ready.reserve(draws.size());
            using TextureKey = std::pair<const Program*, uint64_t>;
            // Sorted and reused across passes: no per-pass allocation once warm, and no
            // std::pmr, which macOS only ships from 14.0 (Perlin targets 12.0).
            static thread_local std::vector<std::pair<TextureKey, conduit::bind_group_handle>> textureGroups;
            textureGroups.clear();
            PackRecent<TextureKey, conduit::bind_group_handle> recentTextures;
            static thread_local std::vector<std::pair<float, Program*>> programByAlpha;
            programByAlpha.clear();
            jshader::PackDrawState baseState = TerrainDraw();
            if (shadowPass) {
                std::memcpy(baseState.modelView, shadowDrawView, sizeof(baseState.modelView));
                std::memcpy(baseState.projection, shadowProjection, sizeof(baseState.projection));
                for (int c = 0; c < 3; c++)
                    for (int rr = 0; rr < 3; rr++)
                        baseState.normalMatrix[c * 3 + rr] = shadowDrawView[c * 4 + rr];
            } else if (hand) {

                const float identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
                std::memcpy(baseState.modelView, identity, sizeof(identity));
                std::memcpy(baseState.projection, handProjection, sizeof(handProjection));
                const float n3[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
                std::memcpy(baseState.normalMatrix, n3, sizeof(n3));
            }
            PipeState commonPipe;
            commonPipe.colorCount = static_cast<uint32_t>(colors.size());
            for (size_t i = 0; i < colors.size(); i++) {
                const conduit::texture_desc* td = gpu.Dev().get_desc(colors[i]);
                commonPipe.colors[i] = td ? td->format : conduit::format::rgba8_unorm;
            }
            commonPipe.depth = conduit::format::d32_float;
            for (const ExternalDraw* d : draws) {
                Ready r;
                const float alphaRef = shadowPass ? 0.1f : d->alphaRef;
                const auto known =
                    std::ranges::find_if(programByAlpha, [&](const auto& e) { return e.first == alphaRef; });
                if (known != programByAlpha.end()) {
                    r.program = known->second;
                } else {
                    r.program = GetProgram(programName, false, nullptr, nullptr, conduit::format::unknown,
                                           AlphaFor(programName, alphaRef));
                    programByAlpha.emplace_back(alphaRef, r.program);
                }
                if (!r.program)
                    continue;
                Program& p = *r.program;
                const conduit::texture_handle skin = d->texture ? d->texture : white;
                const auto texKey = std::make_pair(static_cast<const Program*>(r.program),
                                                   static_cast<uint64_t>(skin.value));
                if (!recentTextures.get(texKey, r.textures)) {
                    auto cachedGroup = std::lower_bound(textureGroups.begin(), textureGroups.end(), texKey,
                                                        [](const auto& e, const TextureKey& k) { return e.first < k; });
                    if (cachedGroup == textureGroups.end() || cachedGroup->first != texKey) {
                        textureOverride = skin;
                        const conduit::bind_group_handle group = Textures(list, p, attached);
                        textureOverride = {};
                        cachedGroup = textureGroups.insert(cachedGroup, {texKey, group});
                    }
                    r.textures = cachedGroup->second;
                    recentTextures.put(texKey, r.textures);
                }
                PipeState st = commonPipe;
                st.depthTest = shadowPass || d->depthTest;
                st.depthWrite = shadowPass || (d->depthTest && d->depthWrite);
                st.depthOp = shadowPass ? conduit::compare_op::less_equal : d->depthOp;
                st.mask = shadowPass ? conduit::color_mask::all : d->colorMask;
                st.blend = !shadowPass && (d->blend || d->additive || d->glintBlend);
                st.src = conduit::blend_factor::src_alpha;
                st.dst = d->additive ? conduit::blend_factor::one : conduit::blend_factor::inv_src_alpha;
                st.srcA = conduit::blend_factor::one;
                st.dstA = conduit::blend_factor::inv_src_alpha;
                if (!shadowPass && d->premultiplied) st.src = conduit::blend_factor::one;
                if (!shadowPass && d->customBlend) {
                    st.src = d->blendSrc;
                    st.dst = d->blendDst;
                    st.srcA = d->blendSrc == conduit::blend_factor::src_alpha ? conduit::blend_factor::one : d->blendSrc;
                    st.dstA = d->blendDst;
                }
                if (!shadowPass && kind == K::Eyes) {
                    st.firstTargetOnly = true;
                    st.blend = true;
                    st.src = conduit::blend_factor::src_alpha;
                    st.dst = conduit::blend_factor::one;
                    st.srcA = conduit::blend_factor::zero;
                    st.dstA = conduit::blend_factor::one;
                }
                if (!shadowPass && kind == K::Lightning) {
                    st.blend = true;
                    st.src = conduit::blend_factor::src_alpha;
                    st.dst = conduit::blend_factor::one;
                }
                if (!shadowPass && d->glintBlend) {

                    st.src = conduit::blend_factor::src_color;
                    st.dst = conduit::blend_factor::one;
                    st.srcA = conduit::blend_factor::zero;
                    st.dstA = conduit::blend_factor::one;
                    st.depthOp = conduit::compare_op::equal;
                    st.depthWrite = false;
                    st.mask = conduit::color_mask::rgb;
                    st.glintFallback = !p.source || p.source->sourceName != "gbuffers_armor_glint";
                }
                if (!shadowPass && !st.glintFallback && pc && pc->blend.set) {
                    st.blend = !pc->blend.off;
                    if (st.blend) {
                        st.src = GlFactor(pc->blend.src);
                        st.dst = GlFactor(pc->blend.dst);
                        st.srcA = GlFactor(pc->blend.srcA);
                        st.dstA = GlFactor(pc->blend.dstA);
                    }
                }
                r.pipe = PipelineFor(p, st);
                if (!r.textures || !r.pipe) {
                    if (loggedMissing.insert(std::string("draw-state:") + programName + (shadowPass ? ":s" : ":m"))
                            .second)
                        Log("jshader", "{}: {} unavailable, draws skipped", programName,
                            !r.textures ? "texture bind group" : "pipeline");
                    continue;
                }
                if (d->buffer) {
                    r.slice = {};
                    r.slice.buffer = d->buffer;
                } else {
                    const ExternalDraw& geometry = d->geometrySource < queued.size() ? queued[d->geometrySource] : *d;
                    if (geometry.ringStamp != frameStamp || !geometry.ring.data) {
                        geometry.ring = gpu.Ring(geometry.vertices.size(), 16);
                        if (geometry.ring.data) {
                            std::memcpy(geometry.ring.data, geometry.vertices.data(), geometry.vertices.size());
                            geometry.ringStamp = frameStamp;
                        }
                    }
                    r.slice = geometry.ring;
                    if (!r.slice.data)
                        continue;
                }
                r.count = d->count;
                r.ranges = d->buffer && !d->ranges.empty() ? &d->ranges : nullptr;
                r.state = baseState;
                if (d->hasOffset) {
                    float* mv = r.state.modelView;
                    for (int rr = 0; rr < 3; rr++)
                        mv[12 + rr] += mv[rr] * d->offset[0] + mv[4 + rr] * d->offset[1] + mv[8 + rr] * d->offset[2];
                }
                r.state.renderStage = stage;
                r.state.overrideEntity = true;
                r.state.entityId = d->entityId;
                r.state.blockEntityId = d->blockEntityId;
                r.state.currentRenderedItemId = d->itemId;
                std::memcpy(r.state.textureMatrix0, d->textureMatrix, sizeof(d->textureMatrix));
                std::memcpy(r.state.entityColor, d->entityColor, sizeof(d->entityColor));
                if (d->glintBlend) {
                    const float strength = std::sqrt(std::max(0.0f, d->glintStrength));
                    for (int i = 0; i < 3; ++i) r.state.colorModulator[i] = strength;
                }
                ready.push_back(r);
            }
            if (ready.empty())
                continue;
            if (shadowPass && loggedMissing.insert(std::string("shadow-drawn:") + programName).second)
                Log("jshader", "{}: {} draws into the {}x{} shadow map", programName, ready.size(), w, h);
            BeginPass(list, colors, depthTarget, w, h, false, nullptr,
                      shadowPass ? "pack entity shadows" : programName);
            bool anyStorage = false;
            conduit::pipeline_handle boundPipeline{};
            conduit::bind_group_handle boundTextures{};
            Program* boundStorageProgram = nullptr;
            conduit::buffer_handle boundVertex{};
            uint64_t boundOffset = 0;
            for (Ready& r : ready) {
                if (!BindUniforms(list, *r.program, r.state)) {
                    if (shadowPass && loggedMissing.insert(std::string("shadow-uniforms:") + programName).second)
                        Log("jshader", "{}: uniform binding failed in the shadow pass", programName);
                    continue;
                }
                const bool pipelineChanged = boundPipeline != r.pipe;
                if (pipelineChanged || boundTextures != r.textures) {
                    list.set_bind_group(1, r.textures);
                    boundTextures = r.textures;
                }
                if (pipelineChanged || boundStorageProgram != r.program) {
                    BindStorage(list, *r.program);
                    boundStorageProgram = r.program;
                }
                if (pipelineChanged) {
                    list.set_pipeline(r.pipe);
                    boundPipeline = r.pipe;
                }
                if (pipelineChanged || boundVertex != r.slice.buffer || boundOffset != r.slice.offset) {
                    list.set_vertex_buffer(0, r.slice.buffer, r.slice.offset);
                    boundVertex = r.slice.buffer;
                    boundOffset = r.slice.offset;
                }
                if (r.ranges) {
                    for (const auto& [first, count] : *r.ranges)
                        list.draw(count, 1, first, 0);
                } else {
                    list.draw(r.count, 1, 0, 0);
                }
                anyStorage = anyStorage || r.program->imageMask;
            }
            list.end_rendering();
            if (anyStorage || !config.bufferObjects.empty())
                StorageBarrier(list, *base);
        }
        draws.clear(); ready.clear();
        if (draws.capacity() > 16384) std::vector<const ExternalDraw*>().swap(draws);
        if (ready.capacity() > 16384) std::vector<Ready>().swap(ready);
    }

    const jshader::ProgramConfig* JavaPack::BlendConfigFor(const std::string& progName) const {

        if (instance)
            if (auto src = instance->Program(progName); src && src->found && !src->sourceName.empty())
                if (const jshader::ProgramConfig* pc = config.Find(src->sourceName))
                    return pc;
        return config.Find(progName);
    }

    void JavaPack::DrawTerrain(conduit::command_list& list) {
        DrawLayers(list, "gbuffers_terrain_solid", {RenderLayer::Solid}, false, false, 8, -1.0f);
        DrawLayers(list, "gbuffers_terrain_cutout", {RenderLayer::Cutout, RenderLayer::CutoutCull}, false,
                   false, 10, 0.5f);
    }

    void JavaPack::DrawTranslucent(conduit::command_list& list) {
        DrawLayers(list, "gbuffers_water", {RenderLayer::Translucent, RenderLayer::TranslucentCull}, true,
                   false, 17, 0.0001f);
    }

    void JavaPack::DrawSkyObjects(conduit::command_list& list, const char* programName, int stage,
                                  conduit::buffer_handle vb, uint32_t first, uint32_t count,
                                  conduit::buffer_handle ring, uint64_t ringOffset, const float* modelView,
                                  conduit::texture_handle texture, bool additive, const float* colorModulator) {
        Program* p = GetProgram(programName, false, nullptr, nullptr, conduit::format::unknown,
                                AlphaFor(programName, -1.0f));
        if (!p || count == 0)
            return;
        std::vector<conduit::texture_handle> colors;
        for (int idx : p->attachments) {
            if (idx < 0 || idx >= jshader::kMaxColorTex)
                idx = 0;
            Buffer& b = bufs[static_cast<size_t>(idx)];
            b.used = true;
            colors.push_back(b.tex[b.cur] ? b.tex[b.cur] : bufs[0].tex[bufs[0].cur]);
        }
        if (colors.empty())
            return;
        textureOverride = texture;
        std::vector<conduit::texture_handle> attached = colors;
        attached.push_back(depth[0]);
        const conduit::bind_group_handle textures = Textures(list, *p, attached);
        textureOverride = {};
        if (!textures)
            return;
        PipeState st;
        st.colorCount = static_cast<uint32_t>(colors.size());
        for (size_t i = 0; i < colors.size(); i++) {
            const conduit::texture_desc* td = gpu.Dev().get_desc(colors[i]);
            st.colors[i] = td ? td->format : conduit::format::rgba8_unorm;
        }
        st.depth = conduit::format::d32_float;
        st.depthTest = false;
        st.depthWrite = false;
        const jshader::ProgramConfig* pc = config.Find(programName);
        st.blend = additive || stage == 5;
        st.src = conduit::blend_factor::src_alpha;
        st.dst = additive ? conduit::blend_factor::one : conduit::blend_factor::inv_src_alpha;
        st.srcA = conduit::blend_factor::one;
        st.dstA = conduit::blend_factor::inv_src_alpha;
        if (pc && pc->blend.set) {
            st.blend = !pc->blend.off;
            if (st.blend) {
                st.src = GlFactor(pc->blend.src);
                st.dst = GlFactor(pc->blend.dst);
                st.srcA = GlFactor(pc->blend.srcA);
                st.dstA = GlFactor(pc->blend.dstA);
            }
        }
        const conduit::pipeline_handle pipe = PipelineFor(*p, st);
        if (!pipe)
            return;
        BeginPass(list, colors, depth[0], width, height, false, nullptr, "pack sky");
        jshader::PackDrawState d = TerrainDraw();
        std::memcpy(d.modelView, modelView, sizeof(d.modelView));
        d.renderStage = stage;
        if (colorModulator)
            std::memcpy(d.colorModulator, colorModulator, sizeof(d.colorModulator));
        if (!BindUniforms(list, *p, d)) {
            list.end_rendering();
            return;
        }
        list.set_bind_group(1, textures);
        BindStorage(list, *p);
        list.set_pipeline(pipe);
        list.set_vertex_buffer(0, ring ? ring : vb,
                             ring ? ringOffset : static_cast<uint64_t>(first) * kPackVertexBytes);
        list.draw(count, 1, 0, 0);
        list.end_rendering();
    }

    void JavaPack::DrawSkyMesh(conduit::command_list& list, const PackMesh& mesh, const SkyLayer& layer) {
        if (mesh.Empty())
            return;
        const gpu::RingSlice slice = gpu.Ring(mesh.SizeBytes(), 16);
        if (!slice.data)
            return;
        std::memcpy(slice.data, mesh.bytes.data(), mesh.SizeBytes());
        DrawSkyObjects(list, layer.program, layer.stage, {}, 0, mesh.count, slice.buffer, slice.offset,
                       layer.modelView, layer.texture, layer.additive, layer.colorModulator);
    }

    void JavaPack::EnsureStarBuffer() {
        if (skyStatic)
            return;
        const sky::StarField stars = sky::Stars();
        starVertexCount = stars.starVertices;
        skyStatic = gpu.CreateStatic(stars.mesh.bytes.data(), stars.mesh.SizeBytes(), conduit::buffer_usage::vertex,
                                     "java pack sky");
    }

    void JavaPack::DrawEndSky(conduit::command_list& list, const float* rotation) {
        if (!skyEndTex)
            return;
        overrideRepeat = true;
        DrawSkyMesh(list, sky::EndBox(), {"gbuffers_skytextured", 3, rotation, skyEndTex});
        overrideRepeat = false;
    }

    void JavaPack::DrawOverworldSky(conduit::command_list& list, const float* rotation) {
        const double angle = frame.sky.sunAngle;
        const glm::mat4 spin =
            glm::rotate(glm::mat4(1.0f), -glm::radians(config.sunPathRotation), glm::vec3(1, 0, 0)) *
            glm::rotate(glm::mat4(1.0f), static_cast<float>(angle), glm::vec3(0, 0, 1));
        float spun[16];
        FromMat(ToMat(rotation) * spin, spun);

        EnsureStarBuffer();
        if (!skyStatic)
            return;

        DrawSkyMesh(list, sky::Dome(frameState.skyColor), {"gbuffers_skybasic", 1, rotation, {}});
        if (frame.sky.sunrise[3] > 0.0f)
            DrawSkyMesh(list, sky::SunriseFan(frame.sky.sunrise, static_cast<float>(angle)),
                        {"gbuffers_skybasic", 2, rotation, {}});

        const float rainAlpha = std::clamp(frame.sky.rainBrightness, 0.0f, 1.0f);
        const float celestial[4] = {1.0f, 1.0f, 1.0f, rainAlpha};
        DrawSkyObjects(list, "gbuffers_skytextured", 4, skyStatic, starVertexCount, 6, {}, 0, spun, skySunTex, true,
                       celestial);
        DrawSkyMesh(list, sky::MoonQuad(frame.sky.moonPhase),
                    {"gbuffers_skytextured", 5, spun, skyMoonTex, true, celestial});

        const float stars = std::clamp(frame.sky.starBrightness * rainAlpha, 0.0f, 1.0f);
        if (stars > 0.0f) {
            const float starColor[4] = {stars, stars, stars, stars};
            DrawSkyObjects(list, "gbuffers_skybasic", 6, skyStatic, 0, starVertexCount, {}, 0, spun, {}, false,
                           starColor);
        }
        if (frame.sky.darkDisc)
            DrawSkyMesh(list, sky::DarkDisc(), {"gbuffers_skybasic", 7, rotation, {}});
    }

    void JavaPack::DrawSky(conduit::command_list& list) {
        if (!instance)
            return;
        float rotation[16] = {};
        std::memcpy(rotation, frameState.modelView, sizeof(float) * 12);
        rotation[15] = 1.0f;
        const std::string_view dimension = instance->DimensionToken();
        if (dimension == "world-1")
            return;
        if (dimension == "world1")
            DrawEndSky(list, rotation);
        else
            DrawOverworldSky(list, rotation);
    }

    bool JavaPack::RunPass(conduit::command_list& list, const std::string& passName, bool toBackbuffer,
                           const Output& out) {
        GpuMark(list, passName);
        Program* p = GetProgram(passName, toBackbuffer);
        if (!p)
            return false;
        const jshader::ProgramConfig* pc = config.Find(passName);
        const float scale = pc && pc->hasScale ? pc->scale : 1.0f;
        uint32_t rw = width, rh = height;
        std::vector<conduit::texture_handle> targets;
        PipeState st;
        st.scene = false;
        if (toBackbuffer) {
            rw = out.width;
            rh = out.height;
            targets.push_back(out.color);
            st.colors[0] = out.colorFormat;
            st.colorCount = 1;
        } else {
            for (int idx : p->attachments) {
                if (idx < 0 || idx >= jshader::kMaxColorTex)
                    idx = 0;
                Buffer& b = bufs[static_cast<size_t>(idx)];
                if (!b.used)
                    b.used = true;
                targets.push_back(b.tex[1 - b.cur]);
                const conduit::texture_desc* td = gpu.Dev().get_desc(b.tex[1 - b.cur]);
                st.colors[st.colorCount++] = td ? td->format : conduit::format::rgba8_unorm;
            }
            if (targets.empty())
                return true;
            const Buffer& b0 = bufs[static_cast<size_t>(
                std::max(0, std::min(p->attachments[0], jshader::kMaxColorTex - 1)))];
            rw = b0.w;
            rh = b0.h;
        }
        const uint32_t vw = std::max(1u, static_cast<uint32_t>(static_cast<float>(rw) * scale));
        const uint32_t vh = std::max(1u, static_cast<uint32_t>(static_cast<float>(rh) * scale));
        if (pc && pc->blend.set && !pc->blend.off) {
            st.blend = true;
            st.src = GlFactor(pc->blend.src);
            st.dst = GlFactor(pc->blend.dst);
            st.srcA = GlFactor(pc->blend.srcA);
            st.dstA = GlFactor(pc->blend.dstA);
        }
        const conduit::bind_group_handle textures = Textures(list, *p, targets);
        const conduit::pipeline_handle pipe = PipelineFor(*p, st);
        if (!textures || !pipe)
            return false;

        std::vector<std::array<float, 4>> clears;
        if (toBackbuffer)
            clears.push_back({0, 0, 0, 1});
        const bool overwrite = !toBackbuffer && !st.blend && !(pc && !pc->blendPerBuffer.empty()) &&
                               vw == rw && vh == rh && p->source &&
                               !p->source->fragment.text.contains("discard") &&
                               !std::getenv("PERLIN_PACK_KEEP_LOADS");
        BeginPass(list, targets, {}, vw, vh, false, toBackbuffer ? &clears : nullptr, "pack pass", overwrite);
        jshader::PackDrawState d;
        const float mv[16] = {2, 0, 0, 0, 0, 2, 0, 0, 0, 0, 1, 0, -1, -1, 0, 1};
        std::memcpy(d.modelView, mv, sizeof(mv));
        d.viewHeight = static_cast<int>(rh);
        if (!BindUniforms(list, *p, d)) {
            list.end_rendering();
            return false;
        }
        list.set_bind_group(1, textures);
        BindStorage(list, *p);
        list.set_pipeline(pipe);
        list.set_vertex_buffer(0, quad);
        list.draw(6, 1, 0, 0);
        list.end_rendering();
        if (p->imageMask || !config.bufferObjects.empty())
            StorageBarrier(list, *p);
        if (trace)
            std::fprintf(stderr, "[jshader] pass %s %ux%u targets %zu\n", passName.c_str(), vw, vh,
                         targets.size());
        for (int idx : p->attachments) {
            if (idx < 0 || idx >= jshader::kMaxColorTex)
                continue;
            Buffer& b = bufs[static_cast<size_t>(idx)];
            b.cur = 1 - b.cur;
        }
        return true;
    }

    void JavaPack::RunChain(conduit::command_list& list, const char* base) {
        const bool shadowChain = std::strcmp(base, "shadowcomp") == 0;
        const uint32_t res = static_cast<uint32_t>(config.shadowMapResolution);
        for (const std::string& n : instance->PassChain(base)) {
            if (!instance->ProgramEnabled(n))
                continue;

            const std::shared_ptr<jshader::ProgramSource> src = instance->Program(n);
            if (src && !src->compute.empty())
                RunCompute(list, n, shadowChain ? res : width, shadowChain ? res : height);
            if (!src || src->fragment.text.empty())
                continue;
            Output unused;
            RunPass(list, n, false, unused);
        }
    }

    void JavaPack::CopyDepth(conduit::command_list& list, conduit::texture_handle src, conduit::texture_handle dst) {
        if (src == dst) return;
        gpu.Transition(list, src, conduit::state::copy_src);
        gpu.Transition(list, dst, conduit::state::copy_dst);
        conduit::texture_copy c;
        const conduit::texture_desc* sd = gpu.Dev().get_desc(src);
        c.width = sd ? sd->width : width;
        c.height = sd ? sd->height : height;
        list.copy_texture(dst, src, std::span<const conduit::texture_copy>(&c, 1));
        gpu.Transition(list, dst, conduit::state::shader_read);
    }

    bool JavaPack::DepthToEngine(conduit::command_list& list, const Output& out) {
        if (!out.depth || !depth[0])
            return false;
        static const jshader::ExpandedSource vs = MakeSource(kFullscreenVertex),
                                             fs = MakeSource(kReverseDepthFragment);
        Program* p = GetProgram("builtin_reverse_depth", true, &vs, &fs);
        if (!p)
            return false;
        PipeState st;
        st.scene = false;
        st.colors[0] = out.colorFormat;
        st.colorCount = 1;
        st.mask = conduit::color_mask::none;
        st.depth = conduit::format::d32_float;
        st.depthTest = true;
        st.depthWrite = true;
        st.depthOp = conduit::compare_op::always;
        const conduit::bind_group_handle textures = Textures(list, *p, {out.color, out.depth});
        const conduit::pipeline_handle pipe = PipelineFor(*p, st);
        if (!textures || !pipe)
            return false;
        BeginPass(list, {out.color}, out.depth, out.width, out.height, false, nullptr, "pack depth");
        jshader::PackDrawState d;
        const float mv[16] = {2, 0, 0, 0, 0, 2, 0, 0, 0, 0, 1, 0, -1, -1, 0, 1};
        std::memcpy(d.modelView, mv, sizeof(mv));
        d.viewHeight = static_cast<int>(out.height);
        const bool bound = BindUniforms(list, *p, d);
        if (bound) {
            list.set_bind_group(1, textures);
            BindStorage(list, *p);
            list.set_pipeline(pipe);
            list.set_vertex_buffer(0, quad);
            list.draw(6, 1, 0, 0);
        }
        list.end_rendering();
        return bound;
    }

    namespace {
        class CpuTimer {
        public:
            CpuTimer(double& sink, const bool& enabled) : sink(sink), enabled(enabled), start(std::chrono::steady_clock::now()) {}
            CpuTimer(const CpuTimer&) = delete;
            CpuTimer& operator=(const CpuTimer&) = delete;
            ~CpuTimer() {
                if (enabled)
                    sink += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            }

        private:
            double& sink;
            const bool& enabled;
            std::chrono::steady_clock::time_point start;
        };

        const char* DebugTexture() {
            static const char* const debugTex = std::getenv("PERLIN_PACK_DEBUG_TEX");
            return debugTex;
        }
    }

    bool JavaPack::PrepareFrame(const FrameParams& params, const Output& out) {
        const float scale = std::clamp(out.scale, 0.25f, 1.0f);
        const uint32_t iw = std::max(1u, static_cast<uint32_t>(static_cast<float>(out.width) * scale));
        const uint32_t ih = std::max(1u, static_cast<uint32_t>(static_cast<float>(out.height) * scale));
        if (width != iw || height != ih || !depth[0]) {
            if (gpu.Api() != conduit::api::webgpu) gpu.Dev().wait_idle();
            DestroyTargets();
            if (!CreateTargets(iw, ih)) {
                lastError = "could not create the shader pack's render targets";
                DestroyTargets();
                return false;
            }
        }
        frame = params;
        lightmapTex = out.lightmap;
        if (shadowSkipState < 0) {
            bool plain = config.images.empty() && config.bufferObjects.empty();
            for (const std::string& n : instance->PassChain("shadowcomp"))
                plain = plain && !instance->ProgramEnabled(n);
            shadowSkipState = plain ? 1 : 0;
        }
        ToGlDepth(params.handProjection, handProjection);
        for (int c = 0; c < 4; c++)
            handProjection[c * 4 + 2] *= 0.125f;
        frameStamp++;

        if (static const bool stats = std::getenv("JSHADER_STATS") != nullptr; stats && frameStamp % 60 == 0)
            std::fprintf(stderr, "[jshader] frame %llu: %u passes, %u feedback copies\n",
                         static_cast<unsigned long long>(frameStamp), statPasses, statCopies);
        statPasses = statCopies = 0;
        return true;
    }

    bool JavaPack::SetupProgramsCompiled() {
        bool ready = true;
        for (const std::string& n : instance->PassChain("setup")) {
            if (!instance->ProgramEnabled(n))
                continue;
            const auto program = instance->Program(n);
            const size_t kernels = program ? program->compute.size() : 0;
            for (size_t i = 0; i < kernels; i++) {
                const bool compiled = GetCompute(n, i) != nullptr;
                const bool compiling = pending.contains("cs:" + n + ":" + std::to_string(i));
                if (!compiled && compiling)
                    ready = false;
            }
        }
        return ready;
    }

    void JavaPack::RunSetupOnce(conduit::command_list& list) {
        if (setupDone || !SetupProgramsCompiled())
            return;
        for (const std::string& n : instance->PassChain("setup"))
            if (instance->ProgramEnabled(n))
                RunCompute(list, n, width, height);
        setupDone = true;
    }

    void JavaPack::RecordScene(conduit::command_list& list, const Output& out) {
        GpuMark(list, "begin");
        RunChain(list, "begin");
        GpuMark(list, "shadow");
        if (!shadowReuse) {
            DrawShadows(list);
            if (config.shadowEnabled && shadowDepth)
                RunChain(list, "shadowcomp");
        }
        GpuMark(list, "prepare");
        RunChain(list, "prepare");
        GpuMark(list, "sky");
        skySunTex = out.sun;
        skyMoonTex = out.moon;
        skyEndTex = out.endSky;
        DrawSky(list);
        GpuMark(list, "terrain");
        DrawTerrain(list);
        GpuMark(list, "entities+hand");
        using K = ExternalDraw::Kind;
        DrawExternal(list,
                     {K::Entity, K::Eyes, K::Glowing, K::Lightning, K::Glint, K::Block, K::Cracks, K::Line,
                      K::Particle},
                     false);
        if (depthTexUsed[2])
            CopyDepth(list, depth[0], depth[2]);
        DrawExternal(list, {K::Hand, K::HandGlint}, false);
        if (depthTexUsed[1])
            CopyDepth(list, depth[0], depth[1]);
        if (DebugTexture()) {
            DrawTranslucent(list);
            return;
        }
        GpuMark(list, "deferred");
        RunChain(list, "deferred");
        GpuMark(list, "translucent");
        DrawTranslucent(list);
        DrawExternal(list, {K::EntityTranslucent, K::BlockTranslucent, K::ParticleTranslucent, K::Clouds, K::Weather},
                     false);
        DrawExternal(list, {K::HandTranslucent}, false);
        RunChain(list, "composite");
    }

    bool JavaPack::CopyColorToOutput(conduit::command_list& list, const Output& out, const char* debugTex) {
        static const jshader::ExpandedSource vs = MakeSource(kFullscreenVertex);
        static const jshader::ExpandedSource fs = [debugTex] {
            std::string copySrc = kCopyColorFragment;
            if (debugTex)
                for (size_t at = copySrc.find("colortex0"); at != std::string::npos;
                     at = copySrc.find("colortex0", at + 1))
                    copySrc.replace(at, 9, std::string("colortex") + debugTex);
            return MakeSource(copySrc.c_str());
        }();
        Program* p = GetProgram("builtin_copy_color", true, &vs, &fs);
        if (!p)
            return false;
        PipeState st;
        st.scene = false;
        st.colors[0] = out.colorFormat;
        st.colorCount = 1;
        const conduit::bind_group_handle textures = Textures(list, *p, {out.color});
        const conduit::pipeline_handle pipe = PipelineFor(*p, st);
        if (!textures || !pipe)
            return false;
        const std::vector<std::array<float, 4>> clears = {{0, 0, 0, 1}};
        BeginPass(list, {out.color}, {}, out.width, out.height, false, &clears, "pack copy");
        jshader::PackDrawState d;
        const float mv[16] = {2, 0, 0, 0, 0, 2, 0, 0, 0, 0, 1, 0, -1, -1, 0, 1};
        std::memcpy(d.modelView, mv, sizeof(mv));
        d.viewHeight = static_cast<int>(out.height);
        const bool bound = BindUniforms(list, *p, d);
        if (bound) {
            list.set_bind_group(1, textures);
            BindStorage(list, *p);
            list.set_pipeline(pipe);
            list.set_vertex_buffer(0, quad);
            list.draw(6, 1, 0, 0);
        }
        list.end_rendering();
        return bound;
    }

    bool JavaPack::Record(conduit::command_list& list, const FrameParams& params, const Output& out) {
        engineDepthReady = false;
        if (!instance || !out.color || out.width == 0 || out.height == 0)
            return false;
        const CpuTimer cpuTimer(timing.cpuMs, timing.on);
        if (!PrepareFrame(params, out))
            return false;
        GpuTimesBegin(list);
        GpuMark(list, "uniforms");
        BuildFrame(params, out);
        // Use the current shadow matrices and skip traversal for cached frames.
        GatherShadowGeometry(params.cameraPosition[0], params.cameraPosition[2]);
        BucketPackDraws(queued, externalByKind);
        GpuMark(list, "clears");
        ClearImages(list, false);
        ClearBuffers(list, params);
        RunSetupOnce(list);
        RecordScene(list, out);

        GpuMark(list, "final");
        const char* debugTex = DebugTexture();
        const bool finished = !debugTex && instance->ProgramExists("final") && RunPass(list, "final", true, out);
        if (!finished && !CopyColorToOutput(list, out, debugTex))
            return false;
        GpuMark(list, "depth to engine");
        engineDepthReady = DepthToEngine(list, out);
        GpuTimesEnd(list);
        return true;
    }

    void JavaPack::GpuTimesBegin(conduit::command_list& list) {
        static const bool on = std::getenv("JSHADER_GPU_TIMES") != nullptr;
        timing.on = on && gpu.Caps().features.timestamp_queries;
        if (!timing.on)
            return;
        const uint32_t slots = std::max(1u, gpu.Frames());
        if (!timing.queries) {
            conduit::query_set_desc qd;
            qd.count = kTimerMarks * slots;
            qd.name = "pack gpu times";
            timing.queries = gpu.Dev().create_query_set(qd);
            timing.readback.assign(slots, {});
            timing.names.assign(slots, {});
            for (auto& b : timing.readback) {
                conduit::buffer_desc bd;
                bd.size = kTimerMarks * sizeof(uint64_t);
                bd.usage = conduit::buffer_usage::copy_dst;
                bd.memory = conduit::memory_class::readback;
                bd.name = "pack gpu times";
                b = gpu.Dev().create_buffer(bd);
            }
            if (!timing.queries) {
                timing.on = false;
                return;
            }
        }
        timing.slot = gpu.FrameSlot() % slots;

        std::vector<std::string>& names = timing.names[timing.slot];
        if (names.size() >= 2) {
            if (const uint8_t* data = gpu.Dev().map(timing.readback[timing.slot])) {
                const uint64_t* t = reinterpret_cast<const uint64_t*>(data);
                const double ns = gpu.Dev().timestamp_period_ns();
                for (size_t i = 0; i + 1 < names.size(); i++)
                    if (t[i + 1] >= t[i])
                        timing.sum[names[i]] += static_cast<double>(t[i + 1] - t[i]) * ns * 1e-6;
                timing.frames++;
            }
        }
        static const int every = [] {
            const char* v = std::getenv("JSHADER_GPU_TIMES");
            return v && std::atoi(v) > 1 ? std::atoi(v) : 120;
        }();
        if (timing.frames >= every) {
            std::vector<std::pair<double, std::string>> rows;
            double total = 0;
            for (const auto& [n, ms] : timing.sum) {
                rows.emplace_back(ms / timing.frames, n);
                total += ms / timing.frames;
            }
            std::sort(rows.rbegin(), rows.rend());
            std::string line = "gpu ms per frame: total " + std::to_string(total).substr(0, 5) +
                               " (cpu recording " + std::to_string(timing.cpuMs / timing.frames).substr(0, 5) + " ms)";
            timing.cpuMs = 0;
            for (const auto& [ms, n] : rows)
                line += ", " + n + " " + std::to_string(ms).substr(0, 5);
            Log("jshader", "{}", line.c_str());
            std::vector<std::pair<double, std::string>> cpuRows;
            for (const auto& [n, ms] : timing.cpuSum)
                cpuRows.emplace_back(ms / timing.frames, n);
            std::sort(cpuRows.rbegin(), cpuRows.rend());
            std::string cpuLine = "cpu ms per frame:";
            for (const auto& [ms, n] : cpuRows)
                cpuLine += " " + n + " " + std::to_string(ms).substr(0, 5) + ",";
            Log("jshader", "{}", cpuLine.c_str());
            timing.cpuSum.clear();
            timing.sum.clear();
            timing.frames = 0;
        }
        names.clear();
        GpuMark(list, "start");
    }

    void JavaPack::GpuMark(conduit::command_list& list, const std::string& name) {
        if (!timing.on)
            return;
        std::vector<std::string>& names = timing.names[timing.slot];
        if (names.size() + 1 >= kTimerMarks)
            return;
        list.write_timestamp(timing.queries, timing.slot * kTimerMarks + static_cast<uint32_t>(names.size()));
        const auto now = std::chrono::steady_clock::now();
        if (!names.empty())
            timing.cpuSum[names.back()] +=
                std::chrono::duration<double, std::milli>(now - timing.cpuLast).count();
        timing.cpuLast = now;
        names.push_back(name);
    }

    void JavaPack::GpuTimesEnd(conduit::command_list& list) {
        if (!timing.on)
            return;
        GpuMark(list, "end");
        std::vector<std::string>& names = timing.names[timing.slot];
        list.resolve_queries(timing.queries, timing.slot * kTimerMarks, static_cast<uint32_t>(names.size()),
                            timing.readback[timing.slot], 0);
    }
}
