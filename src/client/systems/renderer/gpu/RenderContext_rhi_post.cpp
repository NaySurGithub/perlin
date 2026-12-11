#include "client/systems/renderer/gpu/DepthClearPolicy.hpp"
#include "client/systems/renderer/gpu/DrawPartition.hpp"
#include "client/systems/renderer/gpu/PassFusionSearch.hpp"
#include "client/systems/renderer/gpu/FrameGenQuality.hpp"
#include "client/systems/renderer/gpu/RenderContext_rhi.hpp"
#include "client/systems/renderer/gpu/PostEffects.hpp"
#include "client/systems/renderer/gpu/MenuBlurKernel.hpp"
#include "client/systems/renderer/gpu/SubmissionPlanning.hpp"

#include "client/systems/resources/ShaderPack.hpp"
#include "util/Env.hpp"
#include "client/systems/diagnostics/ProfileSettings.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iostream>
#include "util/Log.hpp"

namespace perlin {
    namespace {
        constexpr conduit::format kPostColor = conduit::format::rgba8_unorm;
        constexpr conduit::format kPostDepth = conduit::format::d32_float;

        void StoreMatrix(const glm::dmat4& m, float* out) {
            for (int c = 0; c < 4; c++)
                for (int row = 0; row < 4; row++)
                    out[c * 4 + row] = static_cast<float>(m[c][row]);
        }

        constexpr float kOrigin = 0.0f;
    }

    namespace {
        conduit::texture_handle MakeTarget(gpu::Gpu& gpu, uint32_t w, uint32_t h, conduit::format format,
                                      conduit::texture_usage usage, const char* name, bool reversedDepth = false) {
            conduit::texture_desc td;
            td.format = format;
            td.width = std::max(1u, w);
            td.height = std::max(1u, h);
            td.usage = usage;
            td.name = name;
            if (conduit::has(usage, conduit::texture_usage::depth_target))
                gpu::SetOptimizedDepthClear(td, reversedDepth);
            const conduit::texture_handle t = gpu.Dev().create_texture(td);
            if (t)
                gpu.SetState(t, conduit::state::undefined);
            return t;
        }

        constexpr conduit::texture_usage kColorRt = conduit::texture_usage::color_target | conduit::texture_usage::sampled |
                                               conduit::texture_usage::copy_src | conduit::texture_usage::copy_dst;
    }

    bool RenderContext_rhi::JavaChainReady() const {
        if (!javaActive)
            return false;
        for (Program p : {Program::JavaDeferred, Program::JavaComposite, Program::JavaComposite1,
                          Program::JavaComposite3, Program::JavaComposite4, Program::JavaComposite5,
                          Program::JavaComposite6, Program::JavaComposite7, Program::JavaFinal})
            if (ProgramIndex(p) < 0)
                return false;
        return true;
    }

    bool RenderContext_rhi::EnsureJavaChainTargets(uint32_t w, uint32_t h) {
        const conduit::format kPostColor = javaActive ? conduit::format::rgba16_float : conduit::format::rgba8_unorm;
        const bool aliasScene = post.sceneColor && post.worldW == w && post.worldH == h &&
                                !PERLIN_ENV("PERLIN_NO_BAKED_JAVA_TARGET_REUSE");
        if (aliasScene && post.javaTempC) ReleasePostTexture(post.javaTempC);
        if (post.javaC1 && post.javaC2 && post.javaC3 && post.javaC4 && post.javaC5 && post.javaC7 &&
            post.javaTempA && post.javaTempB && (aliasScene || post.javaTempC) && post.javaChainW == w && post.javaChainH == h)
            return true;
        if (gpu.Api() != conduit::api::webgpu) gpu.Dev().wait_idle();
        for (conduit::texture_handle* t : {&post.javaC1, &post.javaC2, &post.javaC3, &post.javaC4, &post.javaC5,
                                      &post.javaC7, &post.javaTempA, &post.javaTempB, &post.javaTempC}) {
            ReleasePostTexture(*t);
        }
        const auto make = [&](const char* name) {
            conduit::texture_handle t = MakeTarget(gpu, w, h, kPostColor, kColorRt, name);
            if (t)
                postTextures.push_back(t);
            return t;
        };
        post.javaC1 = make("java colortex1");
        post.javaC2 = make("java colortex2");
        post.javaC3 = make("java colortex3");
        post.javaC4 = make("java colortex4");
        post.javaC5 = make("java colortex5");
        post.javaC7 = make("java colortex7");
        post.javaTempA = make("java temp a");
        post.javaTempB = make("java temp b");
        if (!aliasScene) post.javaTempC = make("java temp c");
        post.javaChainClear = true;
        post.javaChainW = w;
        post.javaChainH = h;
        if (!post.javaC1 || !post.javaC2 || !post.javaC3 || !post.javaC4 || !post.javaC5 || !post.javaC7 ||
            !post.javaTempA || !post.javaTempB || (!aliasScene && !post.javaTempC)) {
            Log("render", "could not create java chain targets");
            return false;
        }
        return true;
    }

    void RenderContext_rhi::BuildJavaChainStages() {
        const conduit::format kPostColor = javaActive ? conduit::format::rgba16_float : conduit::format::rgba8_unorm;
        const uint32_t w = static_cast<uint32_t>(plan.w), h = static_cast<uint32_t>(plan.h);
        if (post.javaChainClear) {
            for (auto texture : {post.javaC1, post.javaC2, post.javaC3, post.javaC5, post.javaC7}) {
                Stage clear;
                clear.target.color = texture;
                clear.target.w = w;
                clear.target.h = h;
                clear.target.colorFormat = kPostColor;
                clear.clearColor = true;
                stages.push_back(clear);
            }
            post.javaChainClear = false;
        }

        const auto pushCopy = [&](conduit::texture_handle src, conduit::texture_handle dst) {
            Stage c;
            c.kind = Stage::Kind::Copy;
            c.copySrc = src;
            c.copyDst = dst;
            c.copyW = w;
            c.copyH = h;
            stages.push_back(c);
        };

        {
            Target t;
            t.color = post.javaTempA;
            t.color1 = post.javaTempB;
            // Deferred never samples sceneColor. Its third attachment dies
            // before the world-color snapshot overwrites sceneColor below.
            const auto tempC = post.javaTempC ? post.javaTempC : post.sceneColor;
            t.color2 = tempC;
            t.w = w;
            t.h = h;
            t.colorFormat = kPostColor;
            Stage s;
            s.target = t;
            s.views = {View::JavaDeferred};
            s.overwrite = true;
            stages.push_back(s);
            pushCopy(post.javaTempA, post.worldColor);
            pushCopy(post.javaTempB, post.javaC5);
            pushCopy(tempC, post.javaC4);
        }
        pushCopy(post.worldColor, post.sceneColor);
        pushCopy(post.worldDepth, post.sceneDepth);
        Stage clearWater;
        clearWater.target.color = post.javaC3;
        clearWater.target.w = w;
        clearWater.target.h = h;
        clearWater.target.colorFormat = kPostColor;
        clearWater.clearColor = true;
        stages.push_back(clearWater);
        Stage water;
        water.target.color = post.worldColor;
        water.target.color1 = post.javaC3;
        water.target.depth = post.worldDepth;
        water.target.w = w;
        water.target.h = h;
        water.target.colorFormat = kPostColor;
        water.views = {View::Late};
        stages.push_back(water);
        const struct {
            Program program;
            View view;
            conduit::texture_handle d0, d1;
        } rest[] = {
            {Program::JavaComposite, View::JavaComposite, post.javaC7, post.javaC1},
            {Program::JavaComposite1, View::JavaComposite1, post.worldColor, post.javaC5},
            {Program::JavaComposite3, View::JavaComposite3, post.worldColor, {}},
            {Program::JavaComposite4, View::JavaComposite4, post.javaC3, {}},
            {Program::JavaComposite5, View::JavaComposite5, post.javaC3, {}},
            {Program::JavaComposite6, View::JavaComposite6, post.javaC3, post.javaC2},
            {Program::JavaComposite7, View::JavaComposite7, post.javaC3, {}},
        };
        for (const auto& r : rest) {
            Target t;
            // Baked composite4 only reads colortex0 and writes colortex3.
            // It is full-screen and does not discard or blend, so no feedback copy.
            const bool direct = r.program == Program::JavaComposite4 &&
                                !PERLIN_ENV("PERLIN_NO_BAKED_JAVA_TARGET_REUSE");
            t.color = direct ? r.d0 : post.javaTempA;
            t.w = w;
            t.h = h;
            t.colorFormat = kPostColor;
            if (r.d1)
                t.color1 = post.javaTempB;
            Stage s;
            s.target = t;
            s.views = {r.view};
            s.overwrite = true;
            stages.push_back(s);
            if (!direct) pushCopy(post.javaTempA, r.d0);
            if (r.d1)
                pushCopy(post.javaTempB, r.d1);
        }
        Stage out;
        out.toScreen = !(plan.temporal || plan.finalAA);
        if (plan.temporal || plan.finalAA) {
            out.target.color = post.javaFinal;
            out.target.w = w; out.target.h = h;
            out.target.colorFormat = conduit::format::rgba8_unorm;
        }
        out.views = {View::JavaFinal};
        out.overwrite = true;
        stages.push_back(out);
        {
            ViewData& vd = views[static_cast<size_t>(View::JavaFinal)];
            vd.colorFormat = (plan.temporal || plan.finalAA) ? conduit::format::rgba8_unorm : gpu.TargetFormat();
            vd.depthFormat = conduit::format::unknown;
        }
    }

    void RenderContext_rhi::ReleasePostTexture(conduit::texture_handle& texture) {
        if (!texture) return;
        std::erase(postTextures, texture);
        gpu.DestroyTexture(texture);
        texture = {};
    }

    void RenderContext_rhi::TrimPostTargets(bool blur, bool bloom, bool scene) {
        // Keep frequently toggled effects (especially menu blur) warm. The
        // renderer plans targets before recording this frame; native resources
        // are retired by Conduit after the queues have finished using them.
        const auto idle = [](bool used, uint32_t& age) {
            constexpr uint32_t idleLimit = 120;
            if (used) {
                age = 0;
                return false;
            }
            if (age >= idleLimit) return false;
            return ++age == idleLimit;
        };
        if (!blur) post.histValid = false;
        if (idle(blur, post.histIdle)) {
            for (auto& t : post.hist) ReleasePostTexture(t);
            post.read = 0;
        }
        if (idle(bloom, post.bloomIdle) && post.bloom[0]) ReleaseBloomTargets();
        if (!scene) post.sceneValid = false;
        if (idle(scene, post.sceneIdle)) {
            ReleasePostTexture(post.sceneColor);
            ReleasePostTexture(post.sceneDepth);
        }
    }

    void RenderContext_rhi::DestroyPostTargets() {
        ReleasePostTexture(editorPreviewColor);
        editorPreviewW = editorPreviewH = 0;
        for (conduit::texture_handle* t :
             {&post.worldColor, &post.worldDepth, &post.hist[0],    &post.hist[1], &post.bloom[0],
              &post.bloom[1],   &post.bloom[2],   &post.bloom[3],   &post.up[0],   &post.up[1],
              &post.up[2],      &post.sceneColor, &post.sceneDepth, &post.javaAux, &post.javaC1,
              &post.javaC2,     &post.javaC3,     &post.javaC4,     &post.javaC5,  &post.javaC7,
              &post.javaTempA,  &post.javaTempB,  &post.javaTempC, &post.packLow, &post.packDepth, &post.javaFinal})
            if (*t) {
                gpu.DestroyTexture(*t);
                *t = {};
            }
        post.packLowW = post.packLowH = post.javaFinalW = post.javaFinalH = 0;
        post.worldW = post.worldH = post.upW = post.upH = 0;
        post.worldFormat = conduit::format::unknown;
        post.histIdle = post.bloomIdle = post.sceneIdle = post.inactiveFrames = 0;
        post.read = post.upHistory = 0;
        post.histValid = post.upHistoryValid = post.sceneValid = false;
        postTextures.clear();
    }

    bool RenderContext_rhi::EnsureWorldTargets(uint32_t w, uint32_t h, bool, bool history) {
        const conduit::format format = javaActive ? conduit::format::rgba16_float : conduit::format::rgba8_unorm;
        if (!post.worldColor || !post.worldDepth || post.worldW != w || post.worldH != h || post.worldFormat != format) {
            // A real size/format change may temporarily require two complete
            // sets of large targets. Keep the existing conservative resize wait
            // to avoid GPU memory spikes. Enabling blur alone does not resize.
            if ((post.worldColor || post.worldDepth) && gpu.Api() != conduit::api::webgpu) gpu.Dev().wait_idle();
            DestroyPostTargets();
            post.worldColor = MakeTarget(gpu, w, h, format, kColorRt, "world color");
            post.worldDepth = MakeTarget(gpu, w, h, kPostDepth,
                                         conduit::texture_usage::depth_target | conduit::texture_usage::sampled |
                                             conduit::texture_usage::copy_src,
                                         "world depth", true);
            post.worldW = w;
            post.worldH = h;
            post.worldFormat = format;
            if (!post.worldColor || !post.worldDepth) {
                Log("render", "could not create the offscreen targets; post effects off");
                DestroyPostTargets();
                post.failed = true;
                return false;
            }
            postTextures = {post.worldColor, post.worldDepth};
        }
        if (history && (!post.hist[0] || !post.hist[1])) {
            // Allocate the pair lazily, without recreating unrelated render targets.
            for (auto& t : post.hist) ReleasePostTexture(t);
            post.histValid = false;
            post.read = 0;
            for (auto& t : post.hist) {
                t = MakeTarget(gpu, w, h, format, kColorRt, "blur history");
                if (t) postTextures.push_back(t);
            }
            if (!post.hist[0] || !post.hist[1]) {
                for (auto& t : post.hist) ReleasePostTexture(t);
                Log("render", "could not create the blur history; blur off for this frame");
                plan.blur = false;
            }
        }
        return true;
    }

    bool RenderContext_rhi::EnsureBloomTargets() {
        if (post.bloom[0])
            return true;
        for (int i = 0; i < 4; i++) {
            const uint32_t div = 2u << i;
            post.bloomW[i] = std::max(1u, static_cast<uint32_t>(width) / div);
            post.bloomH[i] = std::max(1u, static_cast<uint32_t>(height) / div);
            post.bloom[i] = MakeTarget(gpu, post.bloomW[i], post.bloomH[i], kPostColor, kColorRt, "bloom");
            if (!post.bloom[i]) {
                for (int j = 0; j <= i; j++)
                    ReleasePostTexture(post.bloom[j]);
                Log("bloom", "could not create the bloom targets; bloom off");
                return false;
            }
            postTextures.push_back(post.bloom[i]);
        }
        return true;
    }

    bool RenderContext_rhi::EnsureUpscaleTargets(uint32_t required) {
        if (!required || required > 3) return false;
        const uint32_t w = static_cast<uint32_t>(width), h = static_cast<uint32_t>(height);
        if (post.upW != w || post.upH != h) {
            if ((post.up[0] || post.up[1] || post.up[2]) && gpu.Api() != conduit::api::webgpu) gpu.Dev().wait_idle();
            for (auto& t : post.up) {
                if (t) {
                    std::erase(postTextures, t);
                    gpu.DestroyTexture(t);
                    t = {};
                }
            }
            post.upHistoryValid = false;
            post.upW = w;
            post.upH = h;
        }
        // Spatial scaling needs just one image; sharpening needs a second.
        // Temporal scaling needs two history images, plus optional sharpening.
        // Keep existing compatible targets warm until a resize or post reset.
        for (uint32_t i = 0; i < required; ++i) {
            if (post.up[i]) continue;
            post.up[i] = MakeTarget(gpu, w, h, kPostColor, kColorRt, "upscaled");
            if (!post.up[i]) {
                post.upHistoryValid = false;
                Log("render", "could not create the upscaler targets; using plain bilinear");
                return false;
            }
            postTextures.push_back(post.up[i]);
        }
        return true;
    }

    bool RenderContext_rhi::EnsureSceneTargets() {
        const conduit::format kPostColor = javaActive ? conduit::format::rgba16_float : conduit::format::rgba8_unorm;
        if (post.sceneColor && post.sceneDepth && post.worldW)
            return true;
        ReleasePostTexture(post.sceneColor);
        ReleasePostTexture(post.sceneDepth);
        post.sceneColor =
            MakeTarget(gpu, post.worldW, post.worldH, kPostColor,
                       javaActive ? kColorRt : (conduit::texture_usage::sampled | conduit::texture_usage::copy_dst |
                                               conduit::texture_usage::copy_src), "scene color");
        post.sceneDepth = MakeTarget(gpu, post.worldW, post.worldH, kPostDepth,
                                     conduit::texture_usage::depth_target | conduit::texture_usage::sampled |
                                         conduit::texture_usage::copy_dst,
                                     "scene depth");
        if (!post.sceneColor || !post.sceneDepth) {
            for (conduit::texture_handle* t : {&post.sceneColor, &post.sceneDepth})
                if (*t) {
                    gpu.DestroyTexture(*t);
                    *t = {};
                }
            return false;
        }
        postTextures.push_back(post.sceneColor);
        postTextures.push_back(post.sceneDepth);
        return true;
    }

    namespace {
        constexpr View kWorldViews[] = {View::World, View::WorldLate, View::Entity, View::Late};
    }

    void RenderContext_rhi::PlanDirectStages(const FrameParams& params) {
        plan.active = false;
        Stage world;
        world.toScreen = true;
        world.useScreenDepth = true;
        world.views = {View::World, View::Entity, View::Late};
        world.clearColor = world.clearDepth = true;
        const float clear[4] = {params.fogColor[0], params.fogColor[1], params.fogColor[2], 1.0f};
        std::memcpy(world.clear, clear, sizeof(clear));
        stages.push_back(world);
    }

    void RenderContext_rhi::PlanOverlayStages() {
        Stage hand;
        hand.toScreen = hand.useScreenDepth = hand.clearDepth = true;
        // The HUD paper doll is drawn after the rest of the HUD and before the debug screen;
        // SplitOverlayStages gives it a depth buffer of its own on the frames that draw it.
        hand.views = {View::Hand, View::Gui, View::HudDoll, View::Debug};
        stages.push_back(hand);
        Stage top;
        top.toScreen = top.useScreenDepth = top.clearDepth = true;
        top.views = {View::Doll, View::Top, View::ExportUi};
        stages.push_back(top);
    }

    void RenderContext_rhi::SplitOverlayStages() {
        // The HUD doll is a 3-D model composited with the HUD (after its controls, before the F3 debug
        // screen, which draws over it). It needs its own cleared depth (the hand's depth is from another
        // projection), so it splits the overlay pass, but only on frames that draw it. An overlay pass with
        // nothing to draw and no colour clear is dropped: on tiled GPUs every pass costs a full tile load
        // and store of the screen.
        const bool doll = !views[static_cast<size_t>(View::HudDoll)].draws.empty();
        auto& out = overlayStageScratch;
        out.clear();
        out.reserve(stages.size() + 1);
        for (Stage& s : stages) {
            if (s.kind == Stage::Kind::Pass && !s.views.empty()) {
                const auto at = std::find(s.views.begin(), s.views.end(), View::HudDoll);
                if (at != s.views.end()) {
                    if (doll && at != s.views.begin()) {
                        Stage rest = s;
                        rest.views.assign(at, s.views.end());
                        rest.clearColor = false;
                        rest.clearDepth = true;
                        s.views.erase(at, s.views.end());
                        out.push_back(std::move(s));
                        out.push_back(std::move(rest));
                        continue;
                    }
                    if (!doll)
                        s.views.erase(at);
                }
                const auto uiOnly = [](View v) {
                    return v == View::HudDoll || v == View::Debug || v == View::Doll || v == View::Top ||
                           v == View::ExportUi;
                };
                if (s.toScreen && !s.clearColor && !s.views.empty() && std::all_of(s.views.begin(), s.views.end(), uiOnly)) {
                    size_t draws = 0;
                    for (View v : s.views)
                        draws += views[static_cast<size_t>(v)].draws.size();
                    if (!draws)
                        continue;
                }
            }
            out.push_back(std::move(s));
        }
        stages.swap(out);
        out.clear();
    }

    void RenderContext_rhi::PlanDirectFrame(const FrameParams& params) {
        PlanDirectStages(params);
        PlanOverlayStages();
    }

    void RenderContext_rhi::ReleaseBloomTargets() {
        for (conduit::texture_handle& t : post.bloom) ReleasePostTexture(t);
    }

    void RenderContext_rhi::ApplyTemporalJitter() {
        const gpu::TemporalJitter jitter = gpu::JitterFor(post.frameIndex++, plan.w, plan.h, kOrigin > 0.5f);
        plan.jitter[0] = jitter.clip[0];
        plan.jitter[1] = jitter.clip[1];
        plan.jitterUv[0] = jitter.uv[0];
        plan.jitterUv[1] = jitter.uv[1];

        glm::mat4& proj = views[static_cast<size_t>(View::World)].proj;
        float m[16];
        std::memcpy(m, glm::value_ptr(proj), sizeof(m));
        gpu::ApplyJitter(m, plan.jitter[0], plan.jitter[1]);
        const glm::mat4 jittered = glm::make_mat4(m);
        for (View v : kWorldViews)
            views[static_cast<size_t>(v)].proj = jittered;
    }

    void RenderContext_rhi::ConfigureWorldViews(conduit::format colorFormat) {
        for (View v : kWorldViews) {
            ViewData& vd = views[static_cast<size_t>(v)];
            vd.w = static_cast<uint32_t>(plan.w);
            vd.h = static_cast<uint32_t>(plan.h);
            vd.colorFormat = colorFormat;
            vd.depthFormat = kPostDepth;
            vd.colorCount = javaActive && post.javaAux ? 2 : 1;
            vd.colorFormat1 = colorFormat;
        }
    }

    bool RenderContext_rhi::EnsureJavaAuxTarget(conduit::format colorFormat) {
        if (post.javaAux && post.worldW == static_cast<uint32_t>(plan.w) && post.worldH == static_cast<uint32_t>(plan.h))
            return true;
        if (post.javaAux)
            gpu.DestroyTexture(post.javaAux);
        post.javaAux = MakeTarget(gpu, static_cast<uint32_t>(plan.w), static_cast<uint32_t>(plan.h), colorFormat,
                                  kColorRt, "java aux");
        if (!post.javaAux)
            return false;
        postTextures.push_back(post.javaAux);
        return true;
    }

    void RenderContext_rhi::PlanWorldStages(const Target& world, const float clear[4]) {
        Stage opaque;
        opaque.target = world;
        opaque.clearColor = opaque.clearDepth = true;
        std::memcpy(opaque.clear, clear, sizeof(float) * 4);
        if (JavaChainReady()) {
            opaque.views = {View::World, View::Entity};
            stages.push_back(opaque);
            post.sceneValid = true;
            views[static_cast<size_t>(View::Late)].colorCount = 2;
        } else if (plan.sceneCopy) {
            opaque.views = {View::World, View::Entity};
            stages.push_back(opaque);
            Stage copyColor;
            copyColor.kind = Stage::Kind::Copy;
            copyColor.copySrc = post.worldColor;
            copyColor.copyDst = post.sceneColor;
            copyColor.copyW = world.w;
            copyColor.copyH = world.h;
            stages.push_back(copyColor);
            Stage copyDepth = copyColor;
            copyDepth.copySrc = post.worldDepth;
            copyDepth.copyDst = post.sceneDepth;
            copyDepth.copyDepth = true;
            stages.push_back(copyDepth);
            Stage late;
            late.target = world;
            late.views = {View::Late};
            stages.push_back(late);
            post.sceneValid = true;
        } else {
            opaque.views = {View::World, View::Entity, View::Late};
            stages.push_back(opaque);
            post.sceneValid = false;
        }
    }

    void RenderContext_rhi::PlanBloomStages(conduit::format colorFormat) {
        static const struct {
            View view;
            int target;
            bool additive;
        } kBloom[7] = {{View::Bloom0, 0, false}, {View::Bloom1, 1, false}, {View::Bloom2, 2, false},
                       {View::Bloom3, 3, false}, {View::Bloom4, 2, true},  {View::Bloom5, 1, true},
                       {View::Bloom6, 0, true}};
        for (const auto& pass : kBloom) {
            Stage s;
            s.target.color = post.bloom[pass.target];
            s.target.w = post.bloomW[pass.target];
            s.target.h = post.bloomH[pass.target];
            s.target.colorFormat = colorFormat;
            s.views = {pass.view};
            s.clearColor = !pass.additive;
            stages.push_back(s);
            ViewData& vd = views[static_cast<size_t>(pass.view)];
            vd.colorFormat = colorFormat;
            vd.depthFormat = conduit::format::unknown;
        }
    }

    void RenderContext_rhi::PlanBlurStage(const Target& world, conduit::format colorFormat) {
        Stage s;
        s.target.color = post.hist[1 - post.read];
        s.target.w = world.w;
        s.target.h = world.h;
        s.target.colorFormat = colorFormat;
        s.views = {View::Blur};
        s.overwrite = true;
        stages.push_back(s);
        ViewData& vd = views[static_cast<size_t>(View::Blur)];
        vd.colorFormat = colorFormat;
        vd.depthFormat = conduit::format::unknown;
    }

    void RenderContext_rhi::PlanUpscaleStages(const FrameParams& params, bool noUpscale, conduit::format colorFormat) {
        const bool spatial = !plan.temporal && plan.scaled && params.upscaler != 0 &&
                             (params.upscaler != 4 || params.upscaleSharpness > 0.001f) && !noUpscale &&
                             ProgramIndex(Program::Upscale) >= 0;
        const bool sharpen = params.upscaleSharpness > 0.001f && ProgramIndex(Program::Upscale) >= 0;
        const auto screenFormat = gpu.TargetFormat();
        const bool native = gpu.Api() == conduit::api::d3d12 || gpu.Api() == conduit::api::vulkan;
        const bool compatibleTarget = native && colorFormat == conduit::format::rgba8_unorm &&
            (screenFormat == conduit::format::rgba8_unorm || screenFormat == conduit::format::bgra8_unorm);
        const bool builtins = builtinPrograms[static_cast<size_t>(Program::Post)] &&
                              builtinPrograms[static_cast<size_t>(Program::Upscale)];
        plan.fusedSpatial = gpu::FuseFilteredOutput(spatial, plan.temporal, sharpen, compatibleTarget, builtins,
            plan.blur || plan.bloom || plan.sceneCopy || params.antiAliasing > 0 ||
            params.modPost.enabled || packActive || javaActive || PackRunning(),
            PERLIN_ENV("PERLIN_NO_POST_FUSION") != nullptr);
        const uint32_t required = (plan.temporal ? 2u : 1u) + unsigned(sharpen) - unsigned(plan.fusedSpatial);
        if (!((plan.temporal || spatial) && (!required || EnsureUpscaleTargets(required)))) {
            plan.fusedSpatial = false;
            plan.temporal = false;
            return;
        }
        const auto addPass = [&](int target, View view) {
            Stage s;
            s.toScreen = target < 0;
            if (!s.toScreen) s.target.color = post.up[target];
            s.target.w = static_cast<uint32_t>(width);
            s.target.h = static_cast<uint32_t>(height);
            s.target.colorFormat = s.toScreen ? screenFormat : colorFormat;
            s.views = {view};
            s.overwrite = true;
            stages.push_back(s);
            ViewData& vd = views[static_cast<size_t>(view)];
            vd.colorFormat = s.target.colorFormat;
            vd.depthFormat = conduit::format::unknown;
        };
        addPass(plan.fusedSpatial && !sharpen ? -1 : plan.temporal ? 1 - post.upHistory : 0, View::Up0);
        if (sharpen)
            addPass(plan.fusedSpatial ? -1 : plan.temporal ? 2 : 1, View::Up1);
    }

    void RenderContext_rhi::PlanOutputStage() {
        Stage out;
        out.toScreen = true;
        out.views = {View::BlurOut};
        out.overwrite = true;
        stages.push_back(out);
        ViewData& vd = views[static_cast<size_t>(View::BlurOut)];
        vd.colorFormat = gpu.TargetFormat();
        vd.depthFormat = conduit::format::unknown;
    }

    void RenderContext_rhi::PlanPost(const FrameParams& params) {
        const conduit::format colorFormat = javaActive ? conduit::format::rgba16_float : conduit::format::rgba8_unorm;
        plan = PostPlan{};
        stages.clear();
        shadowStages.clear();
        static const bool noUpscale = PERLIN_ENV("PERLIN_NO_UPSCALE") != nullptr;
        static const bool noSsr = PERLIN_ENV("PERLIN_NO_SSR") != nullptr;
        static const bool noBloom = PERLIN_ENV("PERLIN_NO_BLOOM") != nullptr;
        static const bool noBlur = PERLIN_ENV("PERLIN_NO_BLUR") != nullptr;

        gpu::PostEffectInputs inputs;
        inputs.width = width;
        inputs.height = height;
        inputs.renderScale = params.renderScale;
        inputs.upscaler = params.upscaler;
        inputs.antiAliasing = params.antiAliasing;
        inputs.bloom = params.bloom;
        inputs.motionBlur = params.motionBlur;
        inputs.menuBlur = std::max(params.menuBlur, params.modPost.enabled ? params.modPost.blur : 0.0f);
        inputs.modEffect = params.modPost.enabled;
        inputs.disableUpscale = noUpscale;
        inputs.disableSsr = noSsr;
        inputs.disableBloom = noBloom;
        inputs.disableBlur = noBlur;
        inputs.hasPostProgram = ProgramIndex(Program::Post) >= 0;
        inputs.hasTemporalProgram = ProgramIndex(Program::Temporal) >= 0;
        inputs.hasBloomProgram = ProgramIndex(Program::Bloom) >= 0;
        inputs.postFailed = post.failed;
        inputs.packSceneCopyWanted = packActive && ShaderPack::Instance().Flag("sceneCopy", false);
        inputs.packRunning = PackRunning();
        inputs.javaActive = javaActive;
        inputs.javaChainReady = JavaChainReady();
        const gpu::PostEffects fx = gpu::ChoosePostEffects(inputs);
        plan.active = fx.active;
        plan.scaled = fx.scaled;
        plan.temporal = fx.temporal;
        plan.bloom = fx.bloom;
        plan.blur = fx.blur;
        plan.sceneCopy = fx.sceneCopy;
        plan.w = fx.w;
        plan.h = fx.h;

        if (!plan.active) {
            TrimPostTargets(false, false, false);
            // When switching into a runtime pack, release the old built-in
            // render targets immediately (different renderer and potentially
            // large allocations). Otherwise keep them warm during brief menu transitions.
            if (post.worldColor && (PackRunning() || post.inactiveFrames >= 120))
                DestroyPostTargets();
            else if (post.worldColor) ++post.inactiveFrames;
            post.histValid = post.sceneValid = false;
            if (!PackRunning() || jpackUpscaler != 3) post.upHistoryValid = false;
            PlanPackUpscale(params);
            PlanDirectFrame(params);
            return;
        }
        post.inactiveFrames = 0;
        if (!EnsureWorldTargets(static_cast<uint32_t>(plan.w), static_cast<uint32_t>(plan.h),
                                plan.temporal || plan.sceneCopy, plan.blur)) {
            PlanDirectFrame(params);
            return;
        }
        if (plan.sceneCopy && !EnsureSceneTargets())
            plan.sceneCopy = false;
        // The final post shader returns directly from its separable menu-blur
        // branch: it never samples bloom, history blending or underwater wobble.
        // Decide after history allocation because that can disable menu blur.
        const bool menuBlurOutput = plan.blur && inputs.menuBlur > 0.01f;
        plan.bloomMasked = plan.bloom && menuBlurOutput;
        plan.bloom = plan.bloom && !menuBlurOutput && EnsureBloomTargets();
        TrimPostTargets(plan.blur, plan.bloom || (menuBlurOutput && fx.bloom), plan.sceneCopy);
        if (!plan.temporal) post.upHistoryValid = false;
        ConfigureWorldViews(colorFormat);

        if (JavaChainReady() &&
            !EnsureJavaChainTargets(static_cast<uint32_t>(plan.w), static_cast<uint32_t>(plan.h))) {
            PlanDirectFrame(params);
            return;
        }
        Target world;
        world.color = post.worldColor;
        world.depth = post.worldDepth;
        if (javaActive) {
            if (!EnsureJavaAuxTarget(colorFormat))
                return;
            world.color1 = post.javaAux;
            world.color2 = post.javaC4;
            for (View v : kWorldViews) {
                ViewData& vd = views[static_cast<size_t>(v)];
                vd.colorCount = 3;
                vd.colorFormat2 = colorFormat;
                vd.colorFormat1 = colorFormat;
            }
        }
        world.w = static_cast<uint32_t>(plan.w);
        world.h = static_cast<uint32_t>(plan.h);
        world.colorFormat = colorFormat;
        const float clear[4] = {params.fogColor[0], params.fogColor[1], params.fogColor[2], 1.0f};
        PlanWorldStages(world, clear);

        if (JavaChainReady() &&
            EnsureJavaChainTargets(static_cast<uint32_t>(plan.w), static_cast<uint32_t>(plan.h))) {
            plan.finalAA = params.antiAliasing > 0 && ProgramIndex(Program::Upscale) >= 0;
            if ((plan.temporal || plan.finalAA) && ProgramIndex(Program::Upscale) >= 0) {
                const uint32_t w = static_cast<uint32_t>(plan.w), h = static_cast<uint32_t>(plan.h);
                if (post.javaFinalW != w || post.javaFinalH != h) ReleasePostTexture(post.javaFinal);
                if (!post.javaFinal) {
                    post.javaFinal = MakeTarget(gpu, w, h, conduit::format::rgba8_unorm, kColorRt, "java temporal input");
                    if (post.javaFinal) postTextures.push_back(post.javaFinal);
                    post.javaFinalW = w; post.javaFinalH = h; post.upHistoryValid = false;
                }
                plan.finalAA = plan.finalAA && static_cast<bool>(post.javaFinal);
                plan.temporal = plan.temporal && post.javaFinal && EnsureUpscaleTargets(params.upscaleSharpness > 0.001f ? 3 : 2);
            } else plan.temporal = false;
            BuildJavaChainStages();
            if (plan.temporal) {
                PlanUpscaleStages(params, noUpscale, conduit::format::rgba8_unorm);
                ApplyTemporalJitter();
                PlanOutputStage();
            } else {
                post.upHistoryValid = false;
                if (plan.finalAA) PlanOutputStage();
                else ReleasePostTexture(post.javaFinal);
            }
            PlanOverlayStages();
            return;
        }
        if (plan.bloom)
            PlanBloomStages(colorFormat);
        if (plan.blur)
            PlanBlurStage(world, colorFormat);
        PlanUpscaleStages(params, noUpscale, colorFormat);
        // Jitter only after we know a resolve pass and its history targets exist.
        if (plan.temporal) ApplyTemporalJitter();
        else post.upHistoryValid = false;
        if (!plan.fusedSpatial) PlanOutputStage();
        PlanOverlayStages();
    }

    bool RenderContext_rhi::PlanPackUpscale(const FrameParams& params) {
        plan.packUpscale = plan.packSharpen = false;
        static const bool noUpscale = PERLIN_ENV("PERLIN_NO_UPSCALE") != nullptr;
        const float scale = noUpscale ? 1.0f : std::clamp(jpackScale, 0.25f, 1.0f);
        const bool temporal = !noUpscale && jpackUpscaler == 3 && ProgramIndex(Program::Temporal) >= 0;
        const bool spatial = !noUpscale && jpackUpscaler != 0 && scale < 0.999f;
        const bool aa = params.antiAliasing > 0;
        const bool want = PackRunning() && (spatial || (!noUpscale && temporal) || aa) &&
                          ProgramIndex(Program::Upscale) >= 0 && width > 0 && height > 0;
        if (!want) {
            ReleasePostTexture(post.packDepth);
            post.upHistoryValid = false;
            if (post.packLow) {
                if (gpu.Api() != conduit::api::webgpu) gpu.Dev().wait_idle();
                postTextures.erase(std::remove(postTextures.begin(), postTextures.end(), post.packLow),
                                   postTextures.end());
                gpu.DestroyTexture(post.packLow);
                post.packLow = {};
                post.packLowW = post.packLowH = 0;
            }
            return false;
        }
        const uint32_t iw = std::max(1u, static_cast<uint32_t>(static_cast<float>(width) * scale));
        const uint32_t ih = std::max(1u, static_cast<uint32_t>(static_cast<float>(height) * scale));
        if (!post.packLow || post.packLowW != iw || post.packLowH != ih) {
            ReleasePostTexture(post.packDepth); post.upHistoryValid = false;
            if (post.packLow) {
                if (gpu.Api() != conduit::api::webgpu) gpu.Dev().wait_idle();
                postTextures.erase(std::remove(postTextures.begin(), postTextures.end(), post.packLow),
                                   postTextures.end());
                gpu.DestroyTexture(post.packLow);
            }
            post.packLow = MakeTarget(gpu, iw, ih, conduit::format::rgba8_unorm, kColorRt, "pack low resolution");
            post.packLowW = post.packLow ? iw : 0;
            post.packLowH = post.packLow ? ih : 0;
            if (!post.packLow)
                return false;
            postTextures.push_back(post.packLow);
        }
        const bool sharpen = (spatial || temporal) && params.upscaleSharpness > 0.001f;
        if (temporal) {
            if (!post.packDepth) {
                post.packDepth = MakeTarget(gpu, iw, ih, kPostDepth,
                    conduit::texture_usage::depth_target | conduit::texture_usage::sampled, "pack temporal depth");
                if (post.packDepth) postTextures.push_back(post.packDepth);
                post.upHistoryValid = false;
            }
            if (post.packDepth && EnsureUpscaleTargets(sharpen ? 3 : 2)) {
                plan.packUpscale = plan.temporal = true; plan.w = static_cast<int>(iw); plan.h = static_cast<int>(ih);
                PlanUpscaleStages(params, noUpscale, conduit::format::rgba8_unorm);
                const auto j = gpu::JitterFor(post.frameIndex++, plan.w, plan.h, kOrigin > 0.5f);
                plan.jitter[0] = j.clip[0]; plan.jitter[1] = j.clip[1];
                plan.jitterUv[0] = j.uv[0]; plan.jitterUv[1] = j.uv[1];
                PlanOutputStage();
                return true;
            }
        }
        ReleasePostTexture(post.packDepth); post.upHistoryValid = false;
        const bool filter = spatial && (jpackUpscaler != 4 || sharpen);
        const uint32_t intermediates = (filter && (sharpen || aa) ? 1u : 0u) + (filter && sharpen && aa ? 1u : 0u);
        if (intermediates && !EnsureUpscaleTargets(intermediates)) return false;
        plan.packUpscale = true;
        plan.packSharpen = filter && sharpen;
        plan.packSpatial = filter;
        plan.finalAA = aa;
        const uint32_t W = static_cast<uint32_t>(width), H = static_cast<uint32_t>(height);
        const auto add = [&](View view, int target) {
            Stage s;
            s.views = {view}; s.overwrite = true;
            ViewData& vd = views[static_cast<size_t>(view)];
            vd.depthFormat = conduit::format::unknown;
            vd.colorFormat = target < 0 ? gpu.TargetFormat() : kPostColor;
            if (target < 0) { s.toScreen = true; s.clearColor = true; }
            else { s.target.color = post.up[target]; s.target.w = W; s.target.h = H; s.target.colorFormat = kPostColor; }
            stages.push_back(s);
        };
        if (filter) {
            add(View::Up0, (sharpen || aa) ? 0 : -1);
            if (sharpen) add(View::Up1, aa ? 1 : -1);
        }
        if (aa || !filter) PlanOutputStage();
        return true;
    }

    void RenderContext_rhi::RecordPackUpscale() {
        if (!post.packLow || !jpackGathered)
            return;
        if (plan.temporal) { RecordTemporalOutput(RecordUpscale(post.packLow, post.packLowW, post.packLowH)); return; }
        const FrameParams& params = frame;
        const uint32_t W = static_cast<uint32_t>(width), H = static_cast<uint32_t>(height);
        const float sharp = std::clamp(params.upscaleSharpness, 0.0f, 1.0f);
        const float mode = jpackUpscaler == 1 ? 0.0f : jpackUpscaler == 4 ? 3.0f : 1.0f;
        const auto pass = [&](View view, conduit::texture_handle from, float m, uint32_t fromW, uint32_t fromH,
                              conduit::format format) {
            uni.Vec4("u_post", 0.0f, kOrigin, 0.0f, 0.0f);
            uni.Vec4("u_up", m, sharp, 0.0f, 0.0f);
            uni.Vec4("u_upSize", static_cast<float>(fromW), static_cast<float>(fromH), static_cast<float>(W),
                     static_cast<float>(H));
            BindTexture("s_cur", from, gpu::SamplerKind::LinearClamp);
            FullscreenPass(view, Program::Upscale, format, W, H, false);
            ResetBindings();
        };
        conduit::texture_handle shown = post.packLow;
        if (plan.packSpatial) {
            pass(View::Up0, post.packLow, mode, post.packLowW, post.packLowH,
                 (plan.packSharpen || plan.finalAA) ? kPostColor : gpu.TargetFormat());
            if (plan.packSharpen) {
                pass(View::Up1, post.up[0], 2.0f, W, H, plan.finalAA ? kPostColor : gpu.TargetFormat());
                shown = post.up[1];
            } else shown = post.up[0];
        }
        if (plan.finalAA || !plan.packSpatial) RecordTemporalOutput(shown);
    }

    void RenderContext_rhi::RecordTemporalOutput(conduit::texture_handle source) {
        const uint32_t W = static_cast<uint32_t>(width), H = static_cast<uint32_t>(height);
        uni.Vec4("u_post", 0.0f, kOrigin, 0.0f, 0.0f);
        uni.Vec4("u_up", 3.0f, 0.0f, static_cast<float>(frame.antiAliasing), 0.0f);
        const auto* src = gpu.Dev().get_desc(source);
        uni.Vec4("u_upSize", static_cast<float>(src ? src->width : W), static_cast<float>(src ? src->height : H),
                 static_cast<float>(W), static_cast<float>(H));
        BindTexture("s_cur", source, gpu::SamplerKind::LinearClamp);
        FullscreenPass(View::BlurOut, Program::Upscale, gpu.TargetFormat(), W, H, false);
        ResetBindings();
    }

    bool RenderContext_rhi::PrepareEditorPreview(conduit::texture_handle image) {
        if (offscreen || editorPreviewRect[2] <= 1 || editorPreviewRect[3] <= 1) {
            ReleasePostTexture(editorPreviewColor);
            return false;
        }
        const auto* desc = gpu.Dev().get_desc(image);
        const uint32_t W = gpu.TargetWidth(), H = gpu.TargetHeight();
        const auto format = gpu.TargetFormat();
        if (!desc || ProgramIndex(Program::Upscale) < 0 || !W || !H ||
            (!conduit::has(desc->usage, conduit::texture_usage::copy_src) && gpu.Api() != conduit::api::d3d12) ||
            !conduit::has(gpu.Caps().format_support(format), conduit::format_use::sampled))
            return false;
        const int x = std::clamp(editorPreviewRect[0], 0, static_cast<int>(W) - 1);
        const int y = std::clamp(editorPreviewRect[1], 0, static_cast<int>(H) - 1);
        const uint32_t w = std::clamp(editorPreviewRect[2], 1, static_cast<int>(W) - x);
        const uint32_t h = std::clamp(editorPreviewRect[3], 1, static_cast<int>(H) - y);
        if (!editorPreviewColor || editorPreviewW != W || editorPreviewH != H || editorPreviewFormat != format) {
            ReleasePostTexture(editorPreviewColor);
            editorPreviewColor = MakeTarget(gpu, W, H, format,
                conduit::texture_usage::sampled | conduit::texture_usage::copy_dst, "replay editor preview");
            editorPreviewW = W; editorPreviewH = H; editorPreviewFormat = format;
        }
        if (!editorPreviewColor) return false;
        ResetBindings();
        uni.Vec4("u_post", 0.0f, kOrigin, 0.0f, 0.0f);
        uni.Vec4("u_up", 0.0f, 0.0f, 0.0f, 0.0f);
        uni.Vec4("u_upSize", static_cast<float>(W), static_cast<float>(H), static_cast<float>(w), static_cast<float>(h));
        BindTexture("s_cur", editorPreviewColor, gpu::SamplerKind::LinearClamp);
        FullscreenPass(View::ReplayPreview, Program::Upscale, format, w, h, false);
        auto& view = views[static_cast<size_t>(View::ReplayPreview)];
        view.x = static_cast<uint32_t>(x); view.y = static_cast<uint32_t>(y);
        return !view.draws.empty();
    }

    void RenderContext_rhi::InsertEditorPreview(const Target& screen) {
        const auto it = std::find_if(stages.begin(), stages.end(), [](const Stage& s) {
            return s.kind == Stage::Kind::Pass && std::find(s.views.begin(), s.views.end(), View::Top) != s.views.end();
        });
        if (it == stages.end()) return;
        const auto index = it - stages.begin();
        Stage copy;
        copy.kind = Stage::Kind::Copy;
        copy.copySrc = screen.color; copy.copyDst = editorPreviewColor;
        copy.copyW = screen.w; copy.copyH = screen.h;
        Stage preview;
        preview.toScreen = true; preview.target = screen; preview.target.depth = {};
        preview.clearColor = true;
        preview.clear[0] = preview.clear[1] = preview.clear[2] = .065f;
        preview.views = {View::ReplayPreview};
        stages.insert(stages.begin() + index, std::move(copy));
        stages.insert(stages.begin() + index + 1, std::move(preview));
    }

    void RenderContext_rhi::FullscreenPass(View view, Program program, conduit::format colorFormat, uint32_t w,
                                           uint32_t h, bool additive) {
        ViewData& vd = views[static_cast<size_t>(view)];
        vd.x = vd.y = 0;
        vd.w = w;
        vd.h = h;
        vd.colorFormat = colorFormat;
        vd.depthFormat = conduit::format::unknown;
        DrawState s = Base(program, false, false, conduit::compare_op::always);
        s.layout = gpu::VertexLayout::Position;
        s.mask = conduit::color_mask::all;
        s.cull = conduit::cull_mode::none;
        if (additive) {
            s.blend = true;
            s.srcColor = s.srcAlpha = conduit::blend_factor::one;
            s.dstColor = s.dstAlpha = conduit::blend_factor::one;
        }
        Submit(view, s, {screenTri, 0}, nullptr, conduit::index_type::u32, 0, 3);
    }

    void RenderContext_rhi::RecordBloom(float strength) {
        const float threshold = 0.82f - 0.12f * std::clamp(strength, 0.0f, 1.0f);
        const float W = static_cast<float>(std::max(1, width)), H = static_cast<float>(std::max(1, height));
        const auto pass = [&](View view, int target, conduit::texture_handle source, float sourceScale, float mode,
                              bool additive) {
            uni.Vec4("u_post", 0.0f, kOrigin, 0.0f, 0.0f);
            uni.Vec4("u_bloomParams", mode, threshold, 0.18f, 0.0f);
            const bool fromWorld = source == post.worldColor && plan.scaled;
            const bool exactTent = additive && mode == 2.0f && target + 1 < 4 &&
                static_cast<float>(post.bloomW[target + 1]) * sourceScale == W &&
                static_cast<float>(post.bloomH[target + 1]) * sourceScale == H;
            uni.Vec4(
                "u_bloomTexel", fromWorld ? 1.0f / static_cast<float>(std::max(1, plan.w)) : sourceScale / W,
                fromWorld ? 1.0f / static_cast<float>(std::max(1, plan.h)) : sourceScale / H, 0.0f, exactTent ? 1.0f : 0.0f);
            BindTexture("s_cur", source, gpu::SamplerKind::LinearClamp);
            FullscreenPass(view, Program::Bloom, kPostColor, post.bloomW[target], post.bloomH[target],
                           additive);
            ResetBindings();
        };
        pass(View::Bloom0, 0, post.worldColor, 1.0f, 0.0f, false);
        pass(View::Bloom1, 1, post.bloom[0], 2.0f, 1.0f, false);
        pass(View::Bloom2, 2, post.bloom[1], 4.0f, 1.0f, false);
        pass(View::Bloom3, 3, post.bloom[2], 8.0f, 1.0f, false);
        pass(View::Bloom4, 2, post.bloom[3], 16.0f, 2.0f, true);
        pass(View::Bloom5, 1, post.bloom[2], 8.0f, 2.0f, true);
        pass(View::Bloom6, 0, post.bloom[1], 4.0f, 2.0f, true);
        RecordSunRays(W, H);
    }

    void RenderContext_rhi::RecordSunRays(float W, float H) {
        const SkyFrame& sky = frame.sky;
        if (!packActive || javaActive || !sky.enabled || frame.cameraMedium != 0)
            return;
        const float sunY = std::cos(sky.sunAngle);
        if (sunY < -0.06f)
            return;
        const glm::vec4 dir(-std::sin(sky.sunAngle), sunY, 0.0f, 0.0f);
        const glm::vec4 clip = glm::make_mat4(frame.skyViewProjection) * glm::vec4(glm::vec3(dir) * 100.0f, 1.0f);
        if (clip.w <= 0.001f)
            return;
        float sx = clip.x / clip.w * 0.5f + 0.5f;
        float sy = clip.y / clip.w * 0.5f + 0.5f;
        if (kOrigin < 0.5f)
            sy = 1.0f - sy;
        const float off = std::max(std::max(-sx, sx - 1.0f), std::max(-sy, sy - 1.0f));
        const float onScreen = 1.0f - std::clamp(off / 0.6f, 0.0f, 1.0f);
        const float low = 1.0f - std::clamp((sunY - 0.05f) / 0.6f, 0.0f, 1.0f);
        const float rain = std::clamp((1.0f - sky.rainBrightness) * 2.0f, 0.0f, 1.0f);
        const float strength = onScreen * (0.35f + 0.65f * low) * (1.0f - rain) *
                               std::clamp((sunY + 0.06f) / 0.1f, 0.0f, 1.0f) * 0.7f * frame.packSettings[25];
        if (strength < 0.01f)
            return;
        const float warm = low;
        uni.Vec4("u_post", 0.0f, kOrigin, 0.0f, 0.0f);
        uni.Vec4("u_bloomParams", 3.0f, 0.0f, 0.0f, 0.0f);
        uni.Vec4("u_bloomTexel", 1.0f / std::max(1.0f, W * 0.25f), 1.0f / std::max(1.0f, H * 0.25f), W / std::max(1.0f, H),
                 0.0f);
        uni.Vec4("u_rays", sx, sy, strength, 2.2f);
        uni.Vec4("u_raysColor", 1.0f, 0.92f - 0.18f * warm, 0.82f - 0.36f * warm, 1.0f);
        BindTexture("s_cur", post.bloom[1], gpu::SamplerKind::LinearClamp);
        FullscreenPass(View::Bloom6, Program::Bloom, kPostColor, post.bloomW[0], post.bloomH[0], true);
        ResetBindings();
    }

    conduit::texture_handle RenderContext_rhi::RecordUpscale(conduit::texture_handle source, uint32_t sourceW,
                                                        uint32_t sourceH) {
        const FrameParams& params = frame;
        const float sharp = std::clamp(params.upscaleSharpness, 0.0f, 1.0f);
        const bool sharpen = sharp > 0.001f && ProgramIndex(Program::Upscale) >= 0;
        const uint32_t W = static_cast<uint32_t>(width), H = static_cast<uint32_t>(height);
        const auto spatialPass = [&](View view, conduit::texture_handle from, float mode, uint32_t fromW,
                                     uint32_t fromH) {
            uni.Vec4("u_post", 0.0f, kOrigin, 0.0f, 0.0f);
            const bool output = plan.fusedSpatial && (view == View::Up1 || !sharpen);
            uni.Vec4("u_up", mode, sharp, 0.0f, output ? 1.0f : 0.0f);
            uni.Vec4("u_upSize", static_cast<float>(fromW), static_cast<float>(fromH), static_cast<float>(W),
                     static_cast<float>(H));
            BindTexture("s_cur", from, gpu::SamplerKind::LinearClamp);
            FullscreenPass(view, Program::Upscale, output ? gpu.TargetFormat() : kPostColor, W, H, false);
            ResetBindings();
        };
        if (!plan.temporal) {
            post.upHistoryValid = false;
            spatialPass(View::Up0, source, params.upscaler == 1 ? 0.0f : params.upscaler == 4 ? 3.0f : 1.0f, sourceW, sourceH);
            if (!sharpen)
                return plan.fusedSpatial ? conduit::texture_handle{} : post.up[0];
            spatialPass(View::Up1, post.up[0], 2.0f, W, H);
            return plan.fusedSpatial ? conduit::texture_handle{} : post.up[1];
        }

        const int write = 1 - post.upHistory;
        const int read = post.upHistory;
        const bool useHistory = post.upHistoryValid && cam.havePrev && !cam.teleported &&
            cam.firstPerson == cam.prevFirstPerson && cam.time >= cam.prevTime && cam.time - cam.prevTime < 0.25 &&
            std::abs(cam.prevProj[0][0] - cam.proj[0][0]) < 0.025 &&
            std::abs(cam.prevProj[1][1] - cam.proj[1][1]) < 0.025;
        const double ratio = static_cast<double>(sourceW) / static_cast<double>(std::max(1u, W));
        const float alpha = static_cast<float>(0.08 + (1.0 - std::min(1.0, ratio)) * 0.2);
        const float ySign = kOrigin > 0.5f ? 1.0f : -1.0f;
        const glm::dmat4 shift = glm::translate(glm::dmat4(1.0), cam.eye);
        const glm::dmat4 curVp = cam.proj * cam.view * shift;
        const glm::dmat4 prevVp = cam.prevProj * cam.prevView * shift;
        float invVp[16], prevVpF[16];
        StoreMatrix(glm::inverse(curVp), invVp);
        StoreMatrix(prevVp, prevVpF);
        uni.Vec4("u_post", 0.0f, kOrigin, 0.0f, 0.0f);
        uni.Vec4("u_taa", alpha, useHistory ? 1.0f : 0.0f, ySign, 0.0f);
        uni.Vec4("u_taaSize", static_cast<float>(sourceW), static_cast<float>(sourceH), static_cast<float>(W),
                 static_cast<float>(H));
        uni.Vec4("u_taaJit", plan.jitterUv[0], plan.jitterUv[1], 0.0f, 0.0f);
        uni.Mat4("u_taaInvVp", invVp);
        uni.Mat4("u_taaPrevVp", prevVpF);
        BindTexture("s_cur", source, gpu::SamplerKind::PointClamp);
        BindTexture("s_depth", plan.packUpscale ? post.packDepth : post.worldDepth, gpu::SamplerKind::PointClamp);
        BindTexture("s_hist", post.up[read], gpu::SamplerKind::LinearClamp);
        FullscreenPass(View::Up0, Program::Temporal, kPostColor, W, H, false);
        ResetBindings();
        post.upHistory = write;
        post.upHistoryValid = true;
        if (!sharpen)
            return post.up[write];
        spatialPass(View::Up1, post.up[write], 2.0f, W, H);
        return plan.fusedSpatial ? conduit::texture_handle{} : post.up[2];
    }

    void RenderContext_rhi::RecordPost() {
        if (plan.packUpscale) {
            RecordPackUpscale();
            return;
        }
        if (!plan.active || !post.worldColor)
            return;
        if (JavaChainReady()) {
            RecordJavaChain();
            if (plan.temporal) RecordTemporalOutput(RecordUpscale(post.javaFinal, plan.w, plan.h));
            else if (plan.finalAA) RecordTemporalOutput(post.javaFinal);
            return;
        }
        const FrameParams& params = frame;
        const float intensity = std::clamp(params.motionBlur, 0.0f, 1.0f);
        const float menuPx = plan.blur ? std::max({0.0f, params.menuBlur, params.modPost.enabled ? params.modPost.blur : 0.0f}) : 0.0f;
        const uint32_t worldW = static_cast<uint32_t>(plan.w), worldH = static_cast<uint32_t>(plan.h);
        const uint32_t W = static_cast<uint32_t>(width), H = static_cast<uint32_t>(height);

        if (plan.bloom)
            RecordBloom(params.bloom);

        const float now = params.timeSeconds;
        const float dt = std::clamp(now - post.lastTime, 1.0f / 480.0f, 0.1f);
        post.lastTime = now;
        float weight = std::pow(0.95f * intensity, dt * 60.0f);
        if (!post.histValid || menuPx > 0.01f)
            weight = 0.0f;
        const int write = 1 - post.read;

        const auto blurKernel = gpu::BuildMenuBlurKernel(menuPx);
        const auto fullscreen = [&](View view, conduit::texture_handle cur, conduit::texture_handle hist, float w,
                                    float dir, uint32_t outW, uint32_t outH, conduit::format fmt, bool aligned) {
            uni.Vec4("u_post", w, kOrigin, menuPx, dir);
            const bool underwater = view == View::BlurOut && packActive && params.cameraMedium == 1;
            uni.Vec4("u_postFx", underwater ? 1.0f : 0.0f, std::fmod(params.timeSeconds, 3600.0f),
                     aligned ? static_cast<float>(blurKernel.pairs) : 0.0f,
                     view == View::BlurOut ? static_cast<float>(params.antiAliasing) : 0.0f);
            const auto* sourceDesc = gpu.Dev().get_desc(cur);
            // The world depth limits edge AA to geometry edges. Every built-in
            // world view renders into it, and the hand and HUD are drawn later.
            const bool depthAA = view == View::BlurOut && params.antiAliasing > 0 && post.worldDepth &&
                                 post.worldW > 0 && post.worldH > 0 &&
                                 builtinPrograms[static_cast<size_t>(Program::Post)];
            uni.Vec4("u_aaSize", static_cast<float>(sourceDesc ? sourceDesc->width : outW),
                     static_cast<float>(sourceDesc ? sourceDesc->height : outH),
                     depthAA ? static_cast<float>(post.worldW) : 0.0f,
                     depthAA ? static_cast<float>(post.worldH) : 0.0f);
            if (depthAA)
                BindTexture("s_depth", post.worldDepth, gpu::SamplerKind::PointClamp);
            uni.Set("u_blurOffsets", blurKernel.offsets.data(), 4);
            uni.Set("u_blurWeights", blurKernel.weights.data(), 4);
            uni.Vec4("u_bloom", plan.bloom && view == View::BlurOut ? params.bloom * 0.55f : 0.0f, 0.0f, 0.0f,
                     0.0f);
            const auto& fx=params.modPost;
            const bool effect=fx.enabled && view==View::BlurOut;
            uni.Vec4("u_modColor",effect?fx.brightness:0.0f,effect?fx.contrast:1.0f,effect?fx.saturation:1.0f,effect?fx.gamma:1.0f);
            uni.Vec4("u_modTint",fx.tint[0],fx.tint[1],fx.tint[2],effect?fx.tintStrength:0.0f);
            uni.Vec4("u_modExtra",effect?fx.vignette:0.0f,fx.vignetteRadius,effect?fx.grayscale:0.0f,effect?fx.invert:0.0f);
            uni.Vec4("u_modEnabled",effect?1.0f:0.0f,0,0,0);
            BindTexture("s_cur", cur, gpu::SamplerKind::LinearClamp);
            BindTexture("s_hist", hist, gpu::SamplerKind::LinearClamp);
            if (plan.bloom)
                BindTexture("s_bloom", post.bloom[0], gpu::SamplerKind::LinearClamp);
            FullscreenPass(view, Program::Post, fmt, outW, outH, false);
            ResetBindings();
        };

        conduit::texture_handle shown = post.worldColor;
        if (plan.blur) {
            fullscreen(View::Blur, post.worldColor, post.histValid ? post.hist[post.read] : post.worldColor,
                       weight, 0.0f, worldW, worldH, kPostColor, true);
            shown = post.hist[write];
        }
        const bool filtered = !stages.empty() && std::ranges::any_of(stages, [](const Stage& s) {
            return !s.views.empty() && s.views.front() == View::Up0;
        });
        if (filtered)
            shown = RecordUpscale(shown, worldW, worldH);

        if (!plan.fusedSpatial)
            fullscreen(View::BlurOut, shown, shown, 0.0f, 1.0f, W, H, gpu.TargetFormat(),
                       filtered || (worldW == W && worldH == H));
        if (plan.blur) {
            post.read = write;
            post.histValid = true;
        } else {
            post.histValid = false;
        }
    }

    void RenderContext_rhi::DestroyFrameGenTargets() {
        for (conduit::texture_handle* t : {&fgen.final, &fgen.hudless, &fgen.depth, &fgen.previousColor, &fgen.previousDepth, &fgen.flow})
            if (*t) {
                gpu.DestroyTexture(*t);
                *t = {};
            }
        fgen.depthSource = {};
        fgen.w = fgen.h = fgen.depthW = fgen.depthH = 0;
        fgen.pendingDepthW = fgen.pendingDepthH = fgen.stableDepthAttempts = 0;
        fgen.valid = fgen.historyValid = false;
        fgen.captureTime = 0.0;
        fgen.flowW = fgen.flowH = 0;
        fgen.flowReady = false;
    }

    bool RenderContext_rhi::EnsureFrameGenTargets(uint32_t w, uint32_t h, conduit::format format) {
        if (!w || !h) return false;
        const uint32_t dw = plan.active && post.worldDepth ? post.worldW : w;
        const uint32_t dh = plan.active && post.worldDepth ? post.worldH : h;
        if (fgen.final && fgen.w == w && fgen.h == h && fgen.format == format) {
            if (fgen.depthW == dw && fgen.depthH == dh) {
                fgen.stableDepthAttempts = 0;
                return true;
            }
            // Dynamic resolution may change on successive frames. Wait for a
            // stable source extent instead of repeatedly stalling the GPU.
            if (fgen.pendingDepthW != dw || fgen.pendingDepthH != dh) {
                fgen.pendingDepthW = dw;
                fgen.pendingDepthH = dh;
                fgen.stableDepthAttempts = 0;
            }
            fgen.historyValid = false;
            fgen.captureTime = 0.0;
            if (++fgen.stableDepthAttempts < 4) return false;
        }
        if (fgen.final)
            if (gpu.Api() != conduit::api::webgpu) gpu.Dev().wait_idle();
        DestroyFrameGenTargets();
        const conduit::texture_usage colorUsage = conduit::texture_usage::sampled | conduit::texture_usage::copy_dst;
        fgen.final = MakeTarget(gpu, w, h, format, colorUsage, "framegen final");
        fgen.hudless = MakeTarget(gpu, w, h, format, colorUsage, "framegen hudless");
        fgen.previousColor = MakeTarget(gpu, w, h, format, colorUsage, "framegen previous color");
        const auto depthUsage = conduit::texture_usage::depth_target | conduit::texture_usage::sampled |
                                conduit::texture_usage::copy_dst;
        fgen.depth = MakeTarget(gpu, dw, dh, kPostDepth, depthUsage, "framegen depth");
        fgen.previousDepth = MakeTarget(gpu, dw, dh, kPostDepth, depthUsage, "framegen previous depth");
        fgen.depthW = dw;
        fgen.depthH = dh;
        fgen.w = w;
        fgen.h = h;
        fgen.format = format;
        // A small portable RGBA8 motion target avoids float-target requirements
        // and bandwidth costs on integrated/mobile graphics.
        const bool shared = gpu.Caps().features.unified_memory ||
                            gpu.Caps().adapter.type == conduit::adapter_type::integrated;
        fgen.flowTile = gpu::FrameGenFlowTile(w, h, shared);
        fgen.flowW = (w - 1) / fgen.flowTile + 1;
        fgen.flowH = (h - 1) / fgen.flowTile + 1;
        const auto support = gpu.Caps().format_support(conduit::format::rgba8_unorm);
        if (ProgramIndex(Program::FrameGenMotion) >= 0 &&
            conduit::has(support, conduit::format_use::sampled) &&
            conduit::has(support, conduit::format_use::color_target))
            fgen.flow = MakeTarget(gpu, fgen.flowW, fgen.flowH, conduit::format::rgba8_unorm,
                conduit::texture_usage::sampled | conduit::texture_usage::color_target, "framegen motion field");
        if (!fgen.final || !fgen.hudless || !fgen.depth || !fgen.previousColor || !fgen.previousDepth) {
            Log("render", "could not create the frame generation targets; frame generation off");
            DestroyFrameGenTargets();
            fgenBlocked = true;
            return false;
        }
        return true;
    }

    namespace {
        glm::dmat4 CameraDelta(const glm::dmat4& prevRelative, const glm::dmat4& relative,
                               const glm::dvec3& prevEye, const glm::dvec3& eye) {
            return relative * glm::translate(glm::dmat4(1.0), prevEye - eye) * glm::inverse(prevRelative);
        }
        glm::dquat DeltaRotation(const glm::dmat4& delta) {
            glm::dquat q = glm::normalize(glm::quat_cast(glm::dmat3(delta)));
            return q.w < 0.0 ? -q : q;
        }
        double ProjectionChange(const glm::dmat4& prev, const glm::dmat4& cur) {
            double change = 0.0;
            for (int c = 0; c < 4; ++c)
                for (int r = 0; r < 4; ++r) {
                    if (!std::isfinite(cur[c][r]) || !std::isfinite(prev[c][r]))
                        return 1.0;
                    change = std::max(change, std::abs(cur[c][r] - prev[c][r]) / std::max(1.0, std::abs(prev[c][r])));
                }
            return change;
        }
    }

    bool RenderContext_rhi::FrameGenWanted(conduit::texture_handle image) const {
        // Capture history independently of the current presentation budget.
        // Java packs use their converted engine depth and stricter color checks.
        if (!frame.frameGenRequested || !CanGenerateFrames() || !image ||
            !cam.haveCur || !cam.havePrev || !cam.relativeValid || !cam.prevRelativeValid ||
            cam.teleported || cam.firstPerson != cam.prevFirstPerson ||
            frame.cameraMedium != 0 || frame.menuBlur > 0.0f || frame.portalOverlay > 0.0f || frame.modPost.enabled)
            return false;
        const glm::dmat4 delta = CameraDelta(cam.prevRelativeView, cam.relativeView, cam.prevEye, cam.eye);
        const glm::dquat q = DeltaRotation(delta);
        const double angle = 2.0 * std::acos(std::clamp(q.w, 0.0, 1.0));
        const double blocks = glm::length(glm::dvec3(delta[3]));
        const double projection = ProjectionChange(cam.prevProj, cam.proj);
        if (!gpu::FrameGenMotionContinuous(angle, blocks, projection))
            return false;
        // Capture consecutive frames even with a stationary camera: animated
        // blocks and other scene changes need temporal history as well.
        const conduit::texture_desc* d = const_cast<gpu::Gpu&>(gpu).Dev().get_desc(image);
        if (!d)
            return false;
        const bool copyable = conduit::has(d->usage, conduit::texture_usage::copy_src) ||
                              const_cast<gpu::Gpu&>(gpu).Api() == conduit::api::d3d12;
        if (!copyable && !fgenBlocked) {
            fgenBlocked = true;
            Log("render", "frame generation needs a swapchain that can be copied from; it stays off here");
        }
        return copyable;
    }

    void RenderContext_rhi::CaptureHudless(conduit::command_list& list, const Target& screen) {
        const auto copy = [&](conduit::texture_handle src, conduit::texture_handle dst, uint32_t w, uint32_t h) {
            gpu.Transition(list, src, conduit::state::copy_src);
            gpu.Transition(list, dst, conduit::state::copy_dst);
            conduit::texture_copy c;
            c.width = w;
            c.height = h;
            list.copy_texture(dst, src, std::span<const conduit::texture_copy>(&c, 1));
            gpu.Transition(list, dst, conduit::state::shader_read);
        };
        const bool packScene = PackRunning() || javaActive;
        const bool blurred = frame.motionBlur > 0.001f;
        fgen.historyValid = gpu::FrameGenConsecutive(fgen.captureTime, cam.prevTime, cam.time) &&
                            fgen.packScene == packScene && fgen.blurred == blurred;
        fgen.packScene = packScene;
        fgen.blurred = blurred;
        fgen.interval = cam.time - cam.prevTime;
        fgen.flowReady = false;
        // Ping-pong textures instead of copying the previous frame again.
        std::swap(fgen.hudless, fgen.previousColor);
        std::swap(fgen.depth, fgen.previousDepth);
        fgen.previousJitter[0] = fgen.jitterUv[0];
        fgen.previousJitter[1] = fgen.jitterUv[1];
        fgen.captureTime = 0.0;
        copy(screen.color, fgen.hudless, fgen.w, fgen.h);
        fgen.jitterUv[0] = fgen.jitterUv[1] = 0.0f;
        fgen.depthSource = {};
        if (plan.active && post.worldDepth && post.worldW == fgen.depthW && post.worldH == fgen.depthH) {
            copy(post.worldDepth, fgen.depth, fgen.depthW, fgen.depthH);
            fgen.depthSource = fgen.depth;
            if (plan.temporal) {
                fgen.jitterUv[0] = plan.jitterUv[0];
                fgen.jitterUv[1] = plan.jitterUv[1];
            }
        } else if (!plan.active && screen.depth && screenDepthW == fgen.depthW && screenDepthH == fgen.depthH) {
            copy(screen.depth, fgen.depth, fgen.depthW, fgen.depthH);
            fgen.depthSource = fgen.depth;
        }
        if (!fgen.depthSource) fgen.historyValid = false;
    }

    void RenderContext_rhi::CaptureFinal(conduit::command_list& list, const Target& screen) {
        if (!fgen.depthSource)
            return;
        // The HUD-less/depth pair is still useful when the budget skips a
        // synthetic present; avoid the extra final-image copy on those frames.
        if (frame.frameGen > 1) {
            gpu.Transition(list, screen.color, conduit::state::copy_src);
            gpu.Transition(list, fgen.final, conduit::state::copy_dst);
            conduit::texture_copy c;
            c.width = fgen.w;
            c.height = fgen.h;
            list.copy_texture(fgen.final, screen.color, std::span<const conduit::texture_copy>(&c, 1));
            gpu.Transition(list, fgen.final, conduit::state::shader_read);
        }
        fgen.delta = CameraDelta(cam.prevRelativeView, cam.relativeView, cam.prevEye, cam.eye);
        fgen.proj = cam.proj;
        fgen.prevToCur = cam.proj * fgen.delta * glm::inverse(cam.prevProj);
        fgen.captureTime = cam.time;
        fgen.cameraMoving = gpu::FrameGenMotionUsable(2.0 * std::acos(std::clamp(DeltaRotation(fgen.delta).w, 0.0, 1.0)),
            glm::length(glm::dvec3(fgen.delta[3])), ProjectionChange(cam.prevProj, cam.proj));
        fgen.valid = frame.frameGen > 1 && (fgen.cameraMoving || fgen.historyValid) &&
                     (!fgen.packScene || fgen.historyValid);
    }

    namespace {
        glm::dmat4 ExtrapolateDelta(const glm::dmat4& delta, double t) {
            const glm::dquat q = DeltaRotation(delta);
            const glm::dquat part = glm::slerp(glm::dquat(1.0, 0.0, 0.0, 0.0), q, t);
            glm::dmat4 step(glm::mat3_cast(part));
            step[3] = glm::dvec4(glm::dvec3(delta[3]) * t, 1.0);
            return step;
        }

        void DepthPlanes(const glm::dmat4& reversedProj, float& nearOut, float& farOut) {
            const glm::dmat4 inv = glm::inverse(reversedProj);
            const glm::dvec4 n = inv * glm::dvec4(0.0, 0.0, 1.0, 1.0);
            const glm::dvec4 f = inv * glm::dvec4(0.0, 0.0, 0.0, 1.0);
            double nearZ = std::fabs(n.w) > 1e-12 ? std::fabs(n.z / n.w) : 0.05;
            double farZ = std::fabs(f.w) > 1e-12 ? std::fabs(f.z / f.w) : 1.0e5;
            if (!std::isfinite(nearZ) || nearZ <= 0.0)
                nearZ = 0.05;
            if (!std::isfinite(farZ) || farZ <= nearZ)
                farZ = 1.0e5;
            nearOut = static_cast<float>(nearZ);
            farOut = static_cast<float>(std::min(farZ, 1.0e5));
        }
    }

    bool RenderContext_rhi::GeneratedFrameSlotReady() {
        if (!initialized || frameOpen || !fgen.valid) return false;
#if defined(__EMSCRIPTEN__)
        if (!FrameSlotReady()) return false;
#elif defined(CONDUIT_FRAME_SLOT_READINESS_ABI)
        if (auto ready = gpu.Dev().next_frame_ready(); ready && !*ready) return false;
#endif
        return true;
    }

    bool RenderContext_rhi::PresentGenerated(int index, int total, double phase) {
        if (!initialized || frameOpen || offscreen || !fgen.valid || !fgen.depthSource || total < 2 ||
            index < 1 || index >= total || ProgramIndex(Program::FrameGen) < 0)
            return false;
        if (gpu.TargetWidth() != fgen.w || gpu.TargetHeight() != fgen.h || gpu.TargetFormat() != fgen.format)
            return false;
        int fw = 0, fh = 0;
        if (!surface || surface->WindowMinimized())
            return false;
        surface->GetFramebufferSize(fw, fh);
        if (fw <= 0 || fh <= 0 || !gpu.SurfaceReadyFor(static_cast<uint32_t>(fw), static_cast<uint32_t>(fh)))
            return false;
        const double t = std::isfinite(phase) && phase >= 0.0 ? std::min(phase, 0.75)
                                                              : static_cast<double>(index) / static_cast<double>(total);
        if (t < 0.01) return false;
        // Compose in clip space on the CPU: the shader never reconstructs
        // absolute world coordinates or divides by a near-zero world W.
        const glm::dmat4 curToNext = fgen.proj * ExtrapolateDelta(fgen.delta, t) * glm::inverse(fgen.proj);
        float nextToCur[16], forward[16], curToPrev[16], prevToCur[16], prevToNext[16], nextToPrev[16];
        StoreMatrix(glm::inverse(curToNext), nextToCur);
        StoreMatrix(curToNext, forward);
        StoreMatrix(glm::inverse(fgen.prevToCur), curToPrev);
        StoreMatrix(fgen.prevToCur, prevToCur);
        const glm::dmat4 previousToNext = curToNext * fgen.prevToCur;
        StoreMatrix(previousToNext, prevToNext);
        StoreMatrix(glm::inverse(previousToNext), nextToPrev);
        float nearZ = 0.05f, farZ = 1.0e5f;
        DepthPlanes(fgen.proj, nearZ, farZ);

        conduit::device& dev = gpu.Dev();
        if (!GeneratedFrameSlotReady()) return false;
        gpu.BeginFrame();
        views[static_cast<size_t>(View::Up0)].draws.clear();
        views[static_cast<size_t>(View::Top)].draws.clear();
        frameOpen = true;
        ResetBindings();
        uni.Vec4("u_post", 0.0f, kOrigin, 0.0f, 0.0f);
        uni.Vec4("u_gen", nearZ, farZ, kOrigin > 0.5f ? 1.0f : -1.0f,
                 fgen.packScene || fgen.blurred ? 1.0f : 0.0f);
        uni.Vec4("u_genSize", static_cast<float>(fgen.w), static_cast<float>(fgen.h),
                 static_cast<float>(fgen.depthW), static_cast<float>(fgen.depthH));
        uni.Vec4("u_genJitter", fgen.jitterUv[0], fgen.jitterUv[1], 0.0f, 0.0f);
        uni.Mat4("u_genNextToCur", nextToCur);
        uni.Mat4("u_genCurToNext", forward);
        uni.Vec4("u_genHistory", fgen.previousJitter[0], fgen.previousJitter[1], static_cast<float>(t), fgen.historyValid ? 1.0f : 0.0f);
        uni.Mat4("u_genCurToPrev", curToPrev);
        uni.Mat4("u_genPrevToCur", prevToCur);
        uni.Mat4("u_genPrevToNext", prevToNext);
        uni.Mat4("u_genNextToPrev", nextToPrev);
        const auto bindInputs = [&](conduit::texture_handle motion) {
            BindTexture("s_hist", fgen.historyValid ? fgen.previousColor : fgen.hudless, gpu::SamplerKind::PointClamp);
            BindTexture("s_sceneDepth", fgen.historyValid ? fgen.previousDepth : fgen.depth, gpu::SamplerKind::PointClamp);
            BindTexture("s_depth", fgen.depthSource, gpu::SamplerKind::PointClamp);
            BindTexture("s_world", fgen.hudless, gpu::SamplerKind::PointClamp);
            BindTexture("s_final", fgen.final, gpu::SamplerKind::PointClamp);
            BindTexture("s_cur", motion, gpu::SamplerKind::PointClamp);
        };
        const float radius = gpu::FrameGenSearchRadius(fgen.interval);
        // Compute the residual motion once, on the first generated present.
        // Later generated frames reuse it. The estimation pass cannot sample
        // its own output; use the HUD-less image as a harmless dummy binding.
        if (fgen.flow && fgen.historyValid && !fgen.flowReady) {
            uni.Vec4("u_genFlow", 1.0f, 0.0f, radius, static_cast<float>(fgen.flowTile));
            bindInputs(fgen.hudless);
            FullscreenPass(View::Up0, Program::FrameGenMotion, conduit::format::rgba8_unorm,
                           fgen.flowW, fgen.flowH, false);
        }
        const bool estimate = !views[static_cast<size_t>(View::Up0)].draws.empty();
        const bool useFlow = fgen.flowReady || estimate;
        uni.Vec4("u_genFlow", 0.0f, useFlow ? 1.0f : 0.0f, radius, static_cast<float>(fgen.flowTile));
        bindInputs(useFlow ? fgen.flow : fgen.hudless);
        FullscreenPass(View::Top, Program::FrameGen, fgen.format, fgen.w, fgen.h, false);
        ResetBindings();
        frameOpen = false;

        bool shown = false;
        conduit::swapchain::image image{};
        if (!views[static_cast<size_t>(View::Top)].draws.empty() &&
            !(!offscreen && surface && surface->WindowMinimized()) && gpu.AcquireImage(image)) {
            if (conduit::command_list* list = dev.acquire_command_list(conduit::queue_type::graphics)) {
                if (!gpu::SurfaceFrameMatches({fgen.w, fgen.h}, {gpu.TargetWidth(), gpu.TargetHeight()},
                                              true, fgen.format == gpu.TargetFormat())) {
                    PresentClearImage(*list, image);
                    gpu.EndFrame();
                    views[static_cast<size_t>(View::Top)].draws.clear();
                    views[static_cast<size_t>(View::Up0)].draws.clear();
                    fgen.valid = fgen.flowReady = false;
                    return false;
                }
                gpu.SetState(image.texture, conduit::state::undefined);
                gpu.Flush(*list);
                for (conduit::texture_handle tex : {fgen.hudless, fgen.final, fgen.depthSource})
                    gpu.Transition(*list, tex, conduit::state::shader_read);
                if (fgen.historyValid) {
                    gpu.Transition(*list, fgen.previousColor, conduit::state::shader_read);
                    gpu.Transition(*list, fgen.previousDepth, conduit::state::shader_read);
                }
                generatedFeatures.TimeEveryFrame(true, false);
                generatedFeatures.GpuBegin(dev, *list, gpu.FrameSlot(), gpu.Frames());
                if (estimate) {
                    Stage motion;
                    motion.overwrite = true;
                    motion.views = {View::Up0};
                    motion.target.color = fgen.flow;
                    motion.target.w = fgen.flowW;
                    motion.target.h = fgen.flowH;
                    motion.target.colorFormat = conduit::format::rgba8_unorm;
                    gpu.Transition(*list, fgen.flow, conduit::state::color_target);
                    RecordStageDraws(*list, motion);
                    gpu.Transition(*list, fgen.flow, conduit::state::shader_read);
                    fgen.flowReady = true;
                }
                Stage s;
                s.toScreen = true;
                s.overwrite = true;
                s.views = {View::Top};
                s.target.color = image.texture;
                s.target.w = gpu.TargetWidth();
                s.target.h = gpu.TargetHeight();
                s.target.colorFormat = gpu.TargetFormat();
                gpu.Transition(*list, image.texture, conduit::state::color_target);
                RecordStageDraws(*list, s);
                generatedFeatures.GpuEnd(*list);
                gpu.Transition(*list, image.texture, conduit::state::present);
                gpu.FlushRings();
                gpu.SubmitFrameGraphics(*list);
                gpu.PresentImage();
                shown = true;
            } else {
                gpu.InvalidateSurface();
            }
        }
        if (!shown) {
            fgen.valid = false;
            fgen.flowReady = false;
        }
        views[static_cast<size_t>(View::Up0)].draws.clear();
        gpu.EndFrame();
        views[static_cast<size_t>(View::Top)].draws.clear();
        return shown;
    }

    void RenderContext_rhi::ReadyForSampling(conduit::command_list& list, const Target& target) {
        Stage stage;
        stage.target = target;
        static thread_local std::vector<gpu::Gpu::TextureTransition> transitions;
        CollectStageTransitions(stage, transitions);
        gpu.TransitionBatch(list, transitions);
    }

    void RenderContext_rhi::CollectStageTransitions(const Stage& stage, std::vector<gpu::Gpu::TextureTransition>& transitions) {
        const auto& target = stage.target;
        transitions.clear();
        const auto ready = [&](conduit::texture_handle t) {
            if (!t || t == target.color || t == target.color1 || t == target.color2 || t == target.depth)
                return;
            const auto state = gpu.StateOf(t);
            if (state != conduit::state::undefined && state != conduit::state::shader_read)
                transitions.push_back({t, conduit::state::shader_read});
        };
        for (conduit::texture_handle t : postTextures)
            ready(t);
        for (const ShadowMap& m : shadow.maps) {
            ready(m.color);
            ready(m.tint);
        }
        ready(shadow.entityColor);
        transitions.push_back({target.color, conduit::state::color_target});
        transitions.push_back({target.color1, conduit::state::color_target});
        transitions.push_back({target.color2, conduit::state::color_target});
        transitions.push_back({target.depth, conduit::state::depth_write, stage.reuseDepth});
    }

    conduit::rendering_desc RenderContext_rhi::StageDesc(const Stage& stage) {
        const Target& target = stage.target;
        conduit::rendering_desc rd;
        rd.color_count = target.color2 ? 3 : target.color1 ? 2 : 1;
        rd.colors[0].texture = target.color;
        const conduit::load_op keep = stage.overwrite ? conduit::load_op::dont_care : conduit::load_op::load;
        // A requested clear must initialize the whole attachment, even if a
        // terrain or sky draw is missing, clipped or still compiling. A reused
        // swapchain image or offscreen target may contain an older frame.
        rd.colors[0].load = stage.clearColor ? conduit::load_op::clear : keep;
        rd.colors[0].store = conduit::store_op::store;
        rd.colors[0].clear = {stage.clear[0], stage.clear[1], stage.clear[2], stage.clear[3]};
        if (target.color1) {
            rd.colors[1].texture = target.color1;
            rd.colors[1].load = stage.clearColor ? conduit::load_op::clear : keep;
            rd.colors[1].store = conduit::store_op::store;
            rd.colors[1].clear = {0.0f, 0.0f, 0.0f, 1.0f};
        }
        if (target.color2) {
            rd.colors[2].texture = target.color2;
            rd.colors[2].load = stage.clearColor ? conduit::load_op::clear : keep;
            rd.colors[2].store = conduit::store_op::store;
            rd.colors[2].clear = {0.0f, 0.0f, 0.0f, 1.0f};
        }
        if (target.depth) {
            rd.depth.texture = target.depth;
            rd.depth.load = stage.clearDepth ? conduit::load_op::clear : conduit::load_op::load;
            rd.depth.store = stage.discardDepth ? conduit::store_op::dont_care : conduit::store_op::store;
            rd.depth.clear_depth = gpu::DepthClearValue(StageReversed(stage));
        }
        rd.name = "pass";
        return rd;
    }

    void RenderContext_rhi::FuseStages(std::vector<Stage>& passes) {
        const auto eligible = [&](const Stage& s) {
            if (s.kind != Stage::Kind::Pass || s.views.empty() || s.reuseDepth) return false;
            // Never move draws across HUD capture, mod hooks, copies or occlusion.
            if (std::ranges::any_of(s.views, [](View v) { return v == View::Hand || v == View::Gui; })) return false;
            return s.clearColor || s.clearDepth || std::ranges::any_of(s.views, [&](View v) {
                return !views[static_cast<size_t>(v)].draws.empty();
            });
        };
        size_t out = 0;
        for (size_t i = 0; i < passes.size(); ++i) {
            auto& next = passes[i];
            // A pass which RunStage would skip is not a real attachment or
            // synchronization boundary. Preserve HUD hooks and depth markers.
            const auto sameTarget = [](const Stage& a, const Stage& b) {
                return a.target.w == b.target.w && a.target.h == b.target.h &&
                    a.target.color == b.target.color && a.target.color1 == b.target.color1 &&
                    a.target.color2 == b.target.color2 && a.target.depth == b.target.depth &&
                    a.target.colorFormat == b.target.colorFormat && a.toScreen == b.toScreen &&
                    a.useScreenDepth == b.useScreenDepth;
            };
            if (out && eligible(passes[out - 1])) {
                const Stage& previous = passes[out - 1];
                const auto skippable = [&](const Stage& s) {
                    return s.kind == Stage::Kind::Pass && !s.clearColor && !s.clearDepth &&
                           !s.reuseDepth && !s.discardDepth && !s.overwrite && !s.views.empty() &&
                           sameTarget(previous, s) && std::ranges::all_of(s.views, [&](View v) {
                               return v != View::Hand && v != View::Gui && views[static_cast<size_t>(v)].draws.empty();
                           });
                };
                const auto compatible = [&](const Stage& s) {
                    return eligible(s) && sameTarget(previous, s) &&
                           conduit::can_fuse_render_passes(StageDesc(previous), StageDesc(s));
                };
                const size_t following = gpu::FindFusionAfterEmpty(std::span<const Stage>(passes), i,
                                                                  skippable, compatible);
                if (following != i) {
                    i = following - 1;
                    continue;
                }
            }
            if (out && eligible(passes[out - 1]) && eligible(next)) {
                auto& first = passes[out - 1];
                if (first.target.w == next.target.w && first.target.h == next.target.h &&
                    first.toScreen == next.toScreen && first.useScreenDepth == next.useScreenDepth &&
                    conduit::can_fuse_render_passes(StageDesc(first), StageDesc(next))) {
                    first.views.insert(first.views.end(), next.views.begin(), next.views.end());
                    first.discardDepth = next.discardDepth;
                    continue;
                }
            }
            if (out != i) passes[out] = std::move(next);
            ++out;
        }
        passes.resize(out);
    }

    void RenderContext_rhi::RunStage(conduit::command_list& list, const Stage& stage) {
        if (stage.kind == Stage::Kind::Copy) {
            if (!stage.copySrc || !stage.copyDst)
                return;
            gpu.Transition(list, stage.copySrc, conduit::state::copy_src);
            gpu.Transition(list, stage.copyDst, conduit::state::copy_dst);
            conduit::texture_copy c;
            c.width = stage.copyW;
            c.height = stage.copyH;
            list.copy_texture(stage.copyDst, stage.copySrc, std::span<const conduit::texture_copy>(&c, 1));
            gpu.Transition(list, stage.copyDst, conduit::state::shader_read);
            return;
        }
        size_t draws = 0;
        for (View v : stage.views)
            draws += views[static_cast<size_t>(v)].draws.size();
        if (!draws && !stage.clearColor && !stage.clearDepth)
            return;
        if (PERLIN_ENV("PERLIN_JAVA_DBG") && stage.toScreen) {
            static int s = 0;
            if (s++ % 60 == 0)
                std::fprintf(stderr, "[javadbg] screen stage draws=%zu\n", draws);
        }
        static thread_local std::vector<gpu::Gpu::TextureTransition> transitions;
        CollectStageTransitions(stage, transitions);
        gpu.TransitionBatch(list, transitions);
        RecordStageDraws(list, stage);
    }

    void RenderContext_rhi::RecordStageDraws(conduit::command_list& list, const Stage& stage) {
        const auto rd = StageDesc(stage);
        list.begin_rendering(rd);
        static const bool viewMarks = diagnostics::Profile().views;
        bool first = true;
        for (View v : stage.views) {
            ViewData& vd = views[static_cast<size_t>(v)];
            if (vd.draws.empty())
                continue;
            if (viewMarks && !first)
                features.Mark(list, ViewName(v));
            first = false;
            list.set_viewport({static_cast<float>(vd.x), static_cast<float>(vd.y), static_cast<float>(vd.w),
                              static_cast<float>(vd.h), 0.0f, 1.0f});
            list.set_scissor({static_cast<int32_t>(vd.x), static_cast<int32_t>(vd.y), vd.w, vd.h});
            Replay(list, vd.draws);
        }
        list.end_rendering();
    }

    bool RenderContext_rhi::RecordParallelDraws(const Stage& stage, conduit::command_list*& list,
                                                std::vector<conduit::command_list*>& ordered) {
        // DX12 tracks legacy texture states in the device. Do not let worker
        // lists record barriers or resolves; only immutable draw work belongs
        // here. Multiple lists form one ordered graphics submission.
        if (gpu.Api() != conduit::api::d3d12 || !gpu.Settings().parallelSceneRecording ||
            stage.kind != Stage::Kind::Pass || diagnostics::Profile().views ||
            PackRunning() || javaActive || packActive || CountedIndirect() ||
            gpu.Dev().stats().pipelines_pending || stage.views.empty() || PERLIN_ENV("PERLIN_SKIP_PIPE")) return false;
        size_t total = 0;
        for (View v : stage.views) total += views[static_cast<size_t>(v)].draws.size();
        std::array<gpu::DrawRange, 4> ranges{};
        const size_t count = gpu::PartitionDraws(total, ranges);
        if (!count) return false;
        // Avoid all HUD hooks and per-draw scissor transitions, whose state
        // across range boundaries would require additional replay metadata.
        if (std::ranges::any_of(stage.views, [&](View v) {
            return v == View::Hand || v == View::Gui ||
                   std::ranges::any_of(views[static_cast<size_t>(v)].draws,
                                      [](const DrawCall& d) { return d.scissor; });
        })) return false;
        const auto rd = StageDesc(stage);
        for (uint32_t i = 0; i < rd.color_count; ++i)
            if (rd.colors[i].resolve) return false;
        auto* continuation = gpu.Dev().acquire_command_list(conduit::queue_type::graphics);
        if (!continuation) return false;
        struct Task {
            RenderContext_rhi* self;
            const Stage* stage;
            conduit::rendering_desc pass;
            gpu::DrawRange range;
        };
        const auto record = [](conduit::command_list& cmd, void* ptr) noexcept {
            const auto& t = *static_cast<const Task*>(ptr);
            cmd.begin_rendering(t.pass);
            size_t base = 0;
            for (View v : t.stage->views) {
                const auto& vd = t.self->views[static_cast<size_t>(v)];
                const size_t end = base + vd.draws.size();
                const size_t lo = std::max(base, t.range.first), hi = std::min(end, t.range.end);
                if (lo < hi) {
                    cmd.set_viewport({static_cast<float>(vd.x), static_cast<float>(vd.y),
                                      static_cast<float>(vd.w), static_cast<float>(vd.h), 0.0f, 1.0f});
                    cmd.set_scissor({static_cast<int32_t>(vd.x), static_cast<int32_t>(vd.y), vd.w, vd.h});
                    t.self->Replay(cmd, std::span<const DrawCall>(vd.draws).subspan(lo - base, hi - lo));
                }
                base = end;
            }
            cmd.end_rendering();
        };
        std::array<Task, 4> tasks{};
        std::array<conduit::recording_job, 4> jobs{};
        for (size_t i = 0; i < count; ++i) {
            tasks[i] = {this, &stage, rd, ranges[i]};
            auto& pass = tasks[i].pass;
            // Clear exactly once. Intermediate lists preserve every attachment.
            for (uint32_t c = 0; c < pass.color_count; ++c) {
                if (i) pass.colors[c].load = conduit::load_op::load;
                if (i + 1 < count) pass.colors[c].store = conduit::store_op::store;
            }
            if (i) pass.depth.load = conduit::load_op::load;
            if (i + 1 < count) pass.depth.store = conduit::store_op::store;
            jobs[i] = {record, &tasks[i]};
        }
        const auto lists = gpu.RecordGraphicsJobs(std::span(jobs).first(count));
        // No shared texture state was changed by workers, so an allocation
        // failure simply uses the original serial pass, including its clear.
        if (lists.size() != count || std::ranges::any_of(lists, [](auto* p) { return !p; })) return false;
        static thread_local std::vector<gpu::Gpu::TextureTransition> transitions;
        CollectStageTransitions(stage, transitions);
        gpu.TransitionBatch(*list, transitions);
        ordered.push_back(list);
        ordered.insert(ordered.end(), lists.begin(), lists.end());
        list = continuation;
        ++parallelDrawPasses;
        parallelDrawCommands += total;
        return true;
    }

    bool RenderContext_rhi::RecordParallelStages(std::span<const Stage> passes, conduit::command_list*& list,
                                                 std::vector<conduit::command_list*>& ordered) {
        // Keep the graphics queue order unchanged. Only CPU recording is
        // concurrent. Never record mod hooks, occlusion, capture or shader-pack
        // callbacks on workers, and never let workers allocate uniform slices.
        if (gpu.Api() != conduit::api::vulkan || !gpu.Settings().parallelSceneRecording || passes.size() < 2 || passes.size() > 16 ||
            diagnostics::Profile().views || PackRunning() ||
            CountedIndirect() || gpu.Dev().stats().pipelines_pending) return false;
        struct PlannedPass {
            const Stage* stage = nullptr;
            std::vector<conduit::texture_barrier> barriers;
            size_t first = 0, end = 0;
        };
        static thread_local std::array<PlannedPass, 16> plan;
        size_t count = 0, draws = 0;
        for (const auto& pass : passes) {
            if (pass.kind != Stage::Kind::Pass ||
                std::ranges::any_of(pass.views, [](View v) { return v == View::Hand || v == View::Gui; })) return false;
            size_t n = 0;
            for (View v : pass.views) n += views[static_cast<size_t>(v)].draws.size();
            if (!n && !pass.clearColor && !pass.clearDepth) continue;
            auto& work = plan[count++];
            work.stage = &pass;
            work.first = draws;
            draws += std::max<size_t>(1, n);
            work.end = draws;
        }
        // Driver/list setup overhead outweighs parallel recording for tiny scenes.
        if (count < 2 || draws < 512) return false;
        auto* continuation = gpu.Dev().acquire_command_list(conduit::queue_type::graphics);
        if (!continuation) return false;
        // Timestamp the entire ordered parallel batch on its preceding list.
        // Do not write queries concurrently from the recording workers.
        features.Mark(*list, "parallel_scene");
        // Plan the texture state machine in original pass order on the render
        // thread, before any worker starts. Recording failure can replay these
        // same barrier lists serially without rolling the state machine back.
        static thread_local std::vector<gpu::Gpu::TextureTransition> transitions;
        for (size_t i = 0; i < count; ++i) {
            CollectStageTransitions(*plan[i].stage, transitions);
            gpu.PlanTransitions(transitions, plan[i].barriers);
        }
        struct Task { RenderContext_rhi* self; std::span<const PlannedPass> passes; };
        const auto record = [](conduit::command_list& cmd, void* ptr) noexcept {
            auto& task = *static_cast<Task*>(ptr);
            for (const auto& pass : task.passes) {
                cmd.barrier(pass.barriers, {});
                task.self->RecordStageDraws(cmd, *pass.stage);
            }
        };
        std::array<gpu::submission::WorkRange, 4> ranges{};
        std::array<Task, 4> tasks{};
        std::array<conduit::recording_job, 4> jobs{};
        const auto work = std::span<const PlannedPass>(plan).first(count);
        // Aim for at least 256 queued draws per recording list; the work
        // partitioner still preserves entire passes and their queue order.
        const size_t budget = std::clamp<size_t>(draws / 256, 2, ranges.size());
        const size_t jobsCount = gpu::submission::PartitionGroups(work, std::span(ranges).first(budget));
        for (size_t i = 0; i < jobsCount; ++i) {
            tasks[i] = {this, work.subspan(ranges[i].first, ranges[i].end - ranges[i].first)};
            jobs[i] = {record, &tasks[i]};
        }
        const auto lists = gpu.RecordGraphicsJobs(std::span(jobs).first(jobsCount));
        if (lists.size() != jobsCount || std::ranges::any_of(lists, [](auto* cmd) { return !cmd; })) {
            Task task{this, work};
            record(*list, &task);
            return true;
        }
        ordered.push_back(list);
        ordered.insert(ordered.end(), lists.begin(), lists.end());
        list = continuation;
        return true;
    }
}
