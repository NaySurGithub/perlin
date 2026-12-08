#include "client/systems/renderer/gpu/FeedbackPoolPlan.hpp"
#include "client/systems/renderer/gpu/PackTargetPolicy.hpp"
#include "client/systems/renderer/gpu/PackFrameWork.hpp"
#include "client/systems/renderer/gpu/PackEntityPolicy.hpp"
#include "client/systems/renderer/gpu/JavaPack.hpp"
#include "client/systems/renderer/gpu/pack/ProgramHelpers.hpp"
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

#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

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

namespace perlin::gpu {
    using namespace pack_detail;
    namespace {

        conduit::format ImageFormat(const std::string& internal, bool& integer) {
            static const std::map<std::string, std::pair<conduit::format, bool>> formats = {
                {"rgba8", {conduit::format::rgba8_unorm, false}},
                {"rgba", {conduit::format::rgba8_unorm, false}},
                {"rgb8", {conduit::format::rgba8_unorm, false}},
                {"rg8", {conduit::format::rg8_unorm, false}},
                {"r8", {conduit::format::r8_unorm, false}},
                {"rgba16f", {conduit::format::rgba16_float, false}},
                {"rgb16f", {conduit::format::rgba16_float, false}},
                {"rg16f", {conduit::format::rg16_float, false}},
                {"r16f", {conduit::format::r16_float, false}},
                {"rgba32f", {conduit::format::rgba32_float, false}},
                {"rgb32f", {conduit::format::rgba32_float, false}},
                {"rg32f", {conduit::format::rg32_float, false}},
                {"r32f", {conduit::format::r32_float, false}},
                {"rgba16", {conduit::format::rgba16_unorm, false}},
                {"rg16", {conduit::format::rg16_unorm, false}},
                {"rgb10_a2", {conduit::format::rgb10a2_unorm, false}},
                {"r11f_g11f_b10f", {conduit::format::r11g11b10_float, false}},
                {"r8ui", {conduit::format::r8_uint, true}},
                {"r16ui", {conduit::format::r16_uint, true}},
                {"r32ui", {conduit::format::r32_uint, true}},
                {"rg32ui", {conduit::format::rg32_uint, true}},
                {"rgba32ui", {conduit::format::rgba32_uint, true}},
                {"r32i", {conduit::format::r32_uint, true}},
                {"rgba32i", {conduit::format::rgba32_uint, true}},
                {"rg32i", {conduit::format::rg32_uint, true}},
                {"r16i", {conduit::format::r16_uint, true}},
                {"r8i", {conduit::format::r8_uint, true}}};
            const auto it = formats.find(jshader::ImageFormatQualifier(internal));
            if (it == formats.end()) {
                integer = false;
                return conduit::format::unknown;
            }
            integer = it->second.second;
            return it->second.first;
        }

        const char* ImageQualifierOf(conduit::format f) {
            using F = conduit::format;
            switch (f) {
            case F::rgba8_unorm:
                return "rgba8";
            case F::rgba16_float:
                return "rgba16f";
            case F::rgba32_float:
                return "rgba32f";
            case F::r8_unorm:
                return "r8";
            case F::rg8_unorm:
                return "rg8";
            case F::r16_float:
                return "r16f";
            case F::rg16_float:
                return "rg16f";
            case F::r32_float:
                return "r32f";
            case F::rg32_float:
                return "rg32f";
            case F::rgba16_unorm:
                return "rgba16";
            case F::rg16_unorm:
                return "rg16";
            case F::rgb10a2_unorm:
                return "rgb10_a2";
            case F::r11g11b10_float:
                return "r11f_g11f_b10f";
            default:
                return "rgba8";
            }
        }

        conduit::format ToFormat(jshader::BufferFormat f) {
            using B = jshader::BufferFormat;
            switch (f) {
            case B::RGBA8:
                return conduit::format::rgba8_unorm;
            case B::RGBA16:
                return conduit::format::rgba16_unorm;
            case B::RGBA16F:
                return conduit::format::rgba16_float;
            case B::RGBA32F:
                return conduit::format::rgba32_float;
            case B::R8:
                return conduit::format::r8_unorm;
            case B::RG8:
                return conduit::format::rg8_unorm;
            case B::R16F:
                return conduit::format::r16_float;
            case B::RG16F:
                return conduit::format::rg16_float;
            case B::R32F:
                return conduit::format::r32_float;

            case B::RGB8:
                return conduit::format::rgba8_unorm;
            case B::RGB16F:
                return conduit::format::rgba16_float;
            case B::R11F_G11F_B10F:
                return conduit::format::r11g11b10_float;
            case B::RGB10_A2:
                return conduit::format::rgb10a2_unorm;
            case B::RG16:
                return conduit::format::rg16_unorm;
            case B::R16:
                return conduit::format::r16_float;
            case B::RGBA8_SNORM:
                return conduit::format::rgba16_float;
            case B::RGB16:
                return conduit::format::rgba16_unorm;
            case B::RGBA32I:
                return conduit::format::rgba32_float;
            case B::RG32F:
                return conduit::format::rg32_float;
            }
            return conduit::format::rgba8_unorm;
        }

        bool IdentChar(char c) {
            return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
        }

        void PatchShadowResolution(std::string& text, int res) {
            static constexpr std::string_view kName = "shadowMapResolution";
            const std::string value = std::to_string(res);
            size_t at = 0;
            while ((at = text.find(kName, at)) != std::string::npos) {
                const size_t end = at + kName.size();
                if ((at > 0 && IdentChar(text[at - 1])) || (end < text.size() && IdentChar(text[end]))) {
                    at = end;
                    continue;
                }
                size_t lineStart = text.rfind('\n', at);
                lineStart = lineStart == std::string::npos ? 0 : lineStart + 1;
                const std::string_view head(text.data() + lineStart, at - lineStart);
                const size_t constAt = head.find("const");
                const size_t intAt = head.find("int");
                size_t eq = end;
                while (eq < text.size() && (text[eq] == ' ' || text[eq] == '\t'))
                    eq++;
                const size_t semi = text.find(';', eq);
                const size_t newline = text.find('\n', eq);
                if (constAt == std::string_view::npos || intAt == std::string_view::npos || eq >= text.size() ||
                    text[eq] != '=' || semi == std::string::npos ||
                    (newline != std::string::npos && newline < semi)) {
                    at = end;
                    continue;
                }
                text.replace(eq + 1, semi - eq - 1, " " + value);
                at = eq + 1 + value.size() + 1;
            }
        }

        std::string TextureStageOf(const std::string& program) {
            const auto starts = [&](const char* p) { return program.starts_with(p); };
            if (starts("shadowcomp"))
                return "shadowcomp";
            if (starts("gbuffers") || starts("shadow") || starts("dh_"))
                return "gbuffers";
            if (starts("deferred"))
                return "deferred";
            if (starts("composite") || starts("final"))
                return "composite";
            if (starts("prepare"))
                return "prepare";
            if (starts("begin"))
                return "begin";
            if (starts("setup"))
                return "setup";
            return "composite";
        }

        std::string CanonicalSamplerName(const std::string& n) {
            static const std::pair<const char*, const char*> table[] = {
                {"gcolor", "colortex0"},    {"gdepth", "colortex1"}, {"gnormal", "colortex2"},
                {"composite", "colortex3"}, {"gaux1", "colortex4"},  {"gaux2", "colortex5"},
                {"gaux3", "colortex6"},     {"gaux4", "colortex7"}};
            for (const auto& e : table)
                if (n == e.first)
                    return e.second;
            return n;
        }

        enum SamplerId : int {
            SPointClamp,
            SLinearClamp,
            SLinearRepeat,
            SPointRepeat,
            SAtlas,
            SCompareLinear,
            SComparePoint,
            SCount
        };

        struct QuadVertex {
            float x, y, z, u, v;
        };
    }

    void JavaPack::Pool::Start(int n) {
        for (int i = 0; i < std::max(1, n); i++)
            threads.emplace_back([this] { Loop(); });
    }

    JavaPack::Pool::~Pool() {
        {
            std::lock_guard<std::mutex> lock(m);
            quit = true;
        }
        cv.notify_all();
        for (auto& t : threads)
            t.join();
    }

    std::shared_future<std::shared_ptr<JavaPack::Converted>>
    JavaPack::Pool::Submit(std::function<std::shared_ptr<Converted>()> fn) {
        auto task = std::make_shared<std::packaged_task<std::shared_ptr<Converted>()>>(std::move(fn));
        auto fut = task->get_future().share();
        {
            std::lock_guard<std::mutex> lock(m);
            jobs.emplace_back([task] { (*task)(); });
        }
        cv.notify_one();
        return fut;
    }

    void JavaPack::Pool::Loop() {
        LowerThreadPriority();
        for (;;) {
            std::function<void()> job;
            {
                std::unique_lock<std::mutex> lock(m);
                cv.wait(lock, [this] { return quit || !jobs.empty(); });
                if (quit && jobs.empty())
                    return;
                job = std::move(jobs.front());
                jobs.pop_front();
            }
            job();
        }
    }

    size_t JavaPack::PackSetHash::operator()(const PackSet& s) const {
        uint64_t h = 1469598103934665603ull;
        for (size_t i = 0; i < s.texture.size(); i++) {
            h = (h ^ s.texture[i].value) * 1099511628211ull;
            h = (h ^ s.sampler[i]) * 1099511628211ull;
            h = (h ^ static_cast<uint64_t>(s.dim[i])) * 1099511628211ull;
        }
        if constexpr (sizeof(size_t) == 4) h ^= h >> 32;
        return static_cast<size_t>(h);
    }

    JavaPack::JavaPack(Gpu& g, ChunkMeshStore& store) : gpu(g), meshes(store) {
        trace = std::getenv("JSHADER_TRACE") != nullptr;
    }

    JavaPack::~JavaPack() {
        for (auto& kv : pending)
            kv.second.wait();
        ReleaseAll();
    }

    void JavaPack::ReleaseAll() {
        conduit::device& dev = gpu.Dev();
        if (gpu.Api() != conduit::api::webgpu) dev.wait_idle();
        DestroyTargets();
        if (timing.queries)
            dev.destroy(timing.queries);
        for (conduit::buffer_handle b : timing.readback)
            if (b)
                dev.destroy(b);
        timing = {};
        for (auto& kv : programs) {
            if (kv.second->vs)
                dev.destroy(kv.second->vs);
            if (kv.second->fs)
                dev.destroy(kv.second->fs);
            if (kv.second->cs)
                dev.destroy(kv.second->cs);
            if (kv.second->computePipeline)
                dev.destroy(kv.second->computePipeline);
        }
        programs.clear();
        for (auto& kv : pipelines)
            if (kv.second)
                dev.destroy(kv.second);
        pipelines.clear();
        recentPipelines.clear();
        for (auto& kv : groups)
            dev.destroy(kv.second);
        groups.clear();
        recentGroups.clear();
        for (conduit::sampler_handle& s : samplers)
            if (s) {
                dev.destroy(s);
                s = {};
            }
        if (pipelineLayout)
            dev.destroy(pipelineLayout);
        if (textureLayout)
            dev.destroy(textureLayout);
        if (imageLayout)
            dev.destroy(imageLayout);
        if (bufferLayout)
            dev.destroy(bufferLayout);
        pipelineLayout = {};
        textureLayout = imageLayout = bufferLayout = {};
        if (skyStatic) {
            gpu.ForgetBuffer(skyStatic);
            dev.destroy(skyStatic);
            skyStatic = {};
        }
        if (quad) {
            gpu.ForgetBuffer(quad);
            dev.destroy(quad);
            quad = {};
        }
        for (conduit::texture_handle t : owned)
            gpu.DestroyTexture(t);
        owned.clear();
        staticTextures.clear();
        if (atlas)
            gpu.DestroyTexture(atlas);
        atlas = {};
        white = flatNormal = blackTex = noise = {};
        customTextures.clear();
        customSamplers.clear();
        customDims.clear();
        customAtlasKeys.clear();
    }

    conduit::texture_handle JavaPack::MakeTexture(uint32_t w, uint32_t h, conduit::format format,
                                             conduit::texture_usage usage, const char* texName) {
        if (gpu.Api() == conduit::api::webgpu &&
            (w > gpu.Caps().limits.max_texture2d || h > gpu.Caps().limits.max_texture2d)) {
            lastError = "shader pack texture exceeds WebGPU dimension limit";
            return {};
        }
        conduit::texture_desc td;
        td.format = format;
        td.width = std::max(1u, w);
        td.height = std::max(1u, h);
        td.usage = usage;
        td.name = texName;
        const conduit::texture_handle t = gpu.Dev().create_texture(td);
        if (t) {
            gpu.SetState(t, conduit::state::undefined);
            owned.push_back(t);
        }
        return t;
    }

    conduit::sampler_handle JavaPack::SamplerFor(int id) {
        conduit::sampler_handle& slot = samplers[static_cast<size_t>(id)];
        if (slot)
            return slot;
        conduit::sampler_desc sd;
        sd.max_anisotropy = 1.0f;
        const auto point = [&] { sd.min = sd.mag = conduit::filter::nearest; };
        switch (id) {
        case SPointClamp:
            point();
            sd.mip = conduit::filter::nearest;
            break;
        case SLinearClamp:
            break;
        case SLinearRepeat:
            sd.u = sd.v = sd.w = conduit::address_mode::repeat;
            break;
        case SPointRepeat:
            point();
            sd.mip = conduit::filter::nearest;
            sd.u = sd.v = sd.w = conduit::address_mode::repeat;
            break;
        case SAtlas:
            point();
            sd.u = sd.v = sd.w = conduit::address_mode::repeat;
            break;
        case SCompareLinear:
            sd.compare = true;
            sd.compare_op = conduit::compare_op::less_equal;
            sd.mip = conduit::filter::nearest;
            break;
        case SComparePoint:
            point();
            sd.mip = conduit::filter::nearest;
            sd.compare = true;
            sd.compare_op = conduit::compare_op::less_equal;
            break;
        }
        slot = gpu.Dev().create_sampler(sd);
        return slot;
    }

    bool JavaPack::CreateLayouts() {
        conduit::device& dev = gpu.Dev();
        std::vector<conduit::bind_layout_entry> entries;
        for (uint32_t s = 0; s < kTextureSlots; s++) {
            entries.push_back({s * 2, conduit::binding_type::sampled_texture,
                               conduit::shader_stage::fragment | conduit::shader_stage::vertex, 1,
                               conduit::texture_dim::tex2d, true});
            entries.push_back({s * 2 + 1, conduit::binding_type::sampler,
                               conduit::shader_stage::fragment | conduit::shader_stage::vertex, 1,
                               conduit::texture_dim::tex2d, true});
        }
        for (auto& e : entries)
            e.stages = conduit::shader_stage::all;
        conduit::bind_layout_desc bl;
        bl.entries = entries;
        bl.name = "java pack textures";
        textureLayout = dev.create_bind_layout(bl);

        std::vector<conduit::bind_layout_entry> imageEntries, bufferEntries;
        for (uint32_t i = 0; i < kImageSlots; i++)
            imageEntries.push_back({i, conduit::binding_type::storage_texture_rw, conduit::shader_stage::all, 1,
                                    conduit::texture_dim::tex2d, false});
        for (uint32_t i = 0; i < kSsboSlots; i++)
            bufferEntries.push_back({i, conduit::binding_type::storage_buffer_rw, conduit::shader_stage::all, 1,
                                     conduit::texture_dim::tex2d, false});
        bl.entries = imageEntries;
        bl.name = "java pack images";
        imageLayout = dev.create_bind_layout(bl);
        bl.entries = bufferEntries;
        bl.name = "java pack buffers";
        bufferLayout = dev.create_bind_layout(bl);
        conduit::pipeline_layout_desc pl;
        pl.sets[0] = gpu.UniformLayout();
        pl.sets[1] = textureLayout;
        if (gpu.Api() != conduit::api::webgpu) {
            pl.sets[2] = imageLayout;
            pl.sets[3] = bufferLayout;
        }
        pl.name = "java pack";
        pipelineLayout = dev.create_pipeline_layout(pl);

        const QuadVertex verts[6] = {{0, 0, 0, 0, 0}, {1, 0, 0, 1, 0}, {1, 1, 0, 1, 1},
                                     {0, 0, 0, 0, 0}, {1, 1, 0, 1, 1}, {0, 1, 0, 0, 1}};
        quad = gpu.CreateStatic(verts, sizeof(verts), conduit::buffer_usage::vertex, "java pack quad");
        return textureLayout && imageLayout && bufferLayout && pipelineLayout && quad;
    }

    conduit::texture_handle JavaPack::UploadStaticTexture(const char* name, uint32_t w, uint32_t h,
                                                          const uint8_t* rgba) {
        conduit::texture_desc td;
        td.format = conduit::format::rgba8_unorm;
        td.width = w;
        td.height = h;
        td.name = name;
        const conduit::texture_handle t = gpu.CreateSampled(td);
        if (t) {
            gpu.WriteTexture(t, 0, 0, 0, w, h, rgba);
            owned.push_back(t);
            staticTextures.push_back(t);
        }
        return t;
    }

    conduit::texture_handle JavaPack::LoadPackTexture(const std::string& file) {
        std::string bytes;
        if (!instance->Source().Read(jshader::StripLeadingSlashes(file), bytes))
            return {};
        int w = 0, h = 0, n = 0;
        unsigned char* data = stbi_load_from_memory(reinterpret_cast<const unsigned char*>(bytes.data()),
                                                    static_cast<int>(bytes.size()), &w, &h, &n, 4);
        if (!data)
            return {};
        const conduit::texture_handle t =
            UploadStaticTexture("pack texture", static_cast<uint32_t>(w), static_cast<uint32_t>(h), data);
        stbi_image_free(data);
        return t;
    }

    conduit::texture_handle JavaPack::LoadRawTexture(const jshader::CustomTexture& ct, conduit::texture_dim& dim) {
        std::string bytes;
        if (!instance->Source().Read(jshader::StripLeadingSlashes(ct.path), bytes))
            return {};
        const auto channelsOf = [](const std::string& f) {
            if (f.starts_with("rgba") || f.starts_with("bgra"))
                return 4;
            if (f.starts_with("rgb") || f.starts_with("bgr"))
                return 3;
            if (f.starts_with("rg"))
                return 2;
            return 1;
        };
        const int srcChannels = channelsOf(ct.pixelFormat);
        const bool bgr = ct.pixelFormat.starts_with("bgr");
        const std::string& type = ct.pixelType;
        const int srcBytes = type == "float" || type == "int" || type == "unsigned_int"       ? 4
                             : type == "half_float" || type == "short" || type == "unsigned_short" ? 2
                                                                                                    : 1;
        const uint64_t texels = static_cast<uint64_t>(ct.width) * ct.height * ct.depth;
        if (texels == 0 || texels > (1ull << 26) || bytes.size() < texels * srcChannels * srcBytes)
            return {};
        const auto fromHalf = [](uint16_t h) {
            const uint32_t sign = (h >> 15) & 1u, exp = (h >> 10) & 0x1fu, mant = h & 0x3ffu;
            float v;
            if (exp == 0)
                v = std::ldexp(static_cast<float>(mant), -24);
            else if (exp == 31)
                v = mant ? std::numeric_limits<float>::quiet_NaN() : std::numeric_limits<float>::infinity();
            else
                v = std::ldexp(static_cast<float>(mant | 0x400u), static_cast<int>(exp) - 25);
            return sign ? -v : v;
        };
        const auto* src = reinterpret_cast<const uint8_t*>(bytes.data());
        const auto read = [&](uint64_t index) -> float {
            const uint8_t* p = src + index * srcBytes;
            if (type == "float") {
                float f;
                std::memcpy(&f, p, 4);
                return f;
            }
            if (type == "half_float") {
                uint16_t h;
                std::memcpy(&h, p, 2);
                return fromHalf(h);
            }
            if (type == "unsigned_short") {
                uint16_t v;
                std::memcpy(&v, p, 2);
                return static_cast<float>(v) / 65535.0f;
            }
            if (type == "short") {
                int16_t v;
                std::memcpy(&v, p, 2);
                return std::max(-1.0f, static_cast<float>(v) / 32767.0f);
            }
            if (type == "unsigned_int") {
                uint32_t v;
                std::memcpy(&v, p, 4);
                return static_cast<float>(v);
            }
            if (type == "int") {
                int32_t v;
                std::memcpy(&v, p, 4);
                return static_cast<float>(v);
            }
            if (type == "byte")
                return std::max(-1.0f, static_cast<float>(static_cast<int8_t>(*p)) / 127.0f);
            return static_cast<float>(*p) / 255.0f;
        };
        const std::string& internal = ct.internalFormat;
        const int dstChannels = channelsOf(internal) == 3 ? 4 : channelsOf(internal);
        const bool isFloat32 = internal.contains("32f");
        const bool isFloat16 = internal.contains("16f") || internal.contains("11f");
        const bool isUnorm16 = !isFloat16 && internal.contains("16") && !internal.contains("16i") &&
                               !internal.contains("16u");
        conduit::format fmt;
        int dstBytes;
        if (isFloat32) {
            fmt = dstChannels == 1 ? conduit::format::r32_float
                  : dstChannels == 2 ? conduit::format::rg32_float
                                     : conduit::format::rgba32_float;
            dstBytes = 4;
        } else if (isFloat16) {
            fmt = dstChannels == 1 ? conduit::format::r16_float
                  : dstChannels == 2 ? conduit::format::rg16_float
                                     : conduit::format::rgba16_float;
            dstBytes = 2;
        } else if (isUnorm16 && dstChannels >= 2) {
            fmt = dstChannels == 2 ? conduit::format::rg16_unorm : conduit::format::rgba16_unorm;
            dstBytes = 2;
        } else {
            fmt = dstChannels == 1 ? conduit::format::r8_unorm
                  : dstChannels == 2 ? conduit::format::rg8_unorm
                                     : conduit::format::rgba8_unorm;
            dstBytes = 1;
        }
        std::vector<uint8_t> out(texels * dstChannels * dstBytes);
        for (uint64_t t = 0; t < texels; t++) {
            float v[4] = {0.0f, 0.0f, 0.0f, 1.0f};
            for (int c = 0; c < srcChannels && c < 4; c++)
                v[c] = read(t * srcChannels + c);
            if (bgr)
                std::swap(v[0], v[2]);
            if (srcChannels == 1 && dstChannels == 4)
                v[1] = v[2] = v[0];
            for (int c = 0; c < dstChannels; c++) {
                uint8_t* d = out.data() + (t * dstChannels + c) * dstBytes;
                if (dstBytes == 4) {
                    std::memcpy(d, &v[c], 4);
                } else if (isFloat16) {
                    const uint16_t h = ToHalf(v[c]);
                    std::memcpy(d, &h, 2);
                } else if (dstBytes == 2) {
                    const uint16_t u = static_cast<uint16_t>(std::lround(std::clamp(v[c], 0.0f, 1.0f) * 65535.0f));
                    std::memcpy(d, &u, 2);
                } else {
                    *d = static_cast<uint8_t>(std::lround(std::clamp(v[c], 0.0f, 1.0f) * 255.0f));
                }
            }
        }
        conduit::texture_desc td;
        td.format = fmt;
        td.width = static_cast<uint32_t>(ct.width);
        td.height = static_cast<uint32_t>(ct.height);
        td.depth_or_layers = static_cast<uint32_t>(ct.depth);
        td.dim = ct.dims == 3 ? conduit::texture_dim::tex3d : conduit::texture_dim::tex2d;
        td.name = "pack raw texture";
        const conduit::texture_handle t = gpu.CreateSampled(td);
        if (!t)
            return {};
        const uint64_t slice = static_cast<uint64_t>(ct.width) * ct.height * dstChannels * dstBytes;
        for (int z = 0; z < ct.depth; z++)
            gpu.WriteTexture(t, static_cast<uint32_t>(z), 0, 0, td.width, td.height, out.data() + slice * z);
        owned.push_back(t);
        staticTextures.push_back(t);
        dim = td.dim;
        return t;
    }

    int JavaPack::SamplerForPackTexture(const std::string& file) {
        std::string meta;
        jshader::SamplerFlags flags;
        if (instance->Source().Read(jshader::StripLeadingSlashes(file) + ".mcmeta", meta))
            flags = jshader::ParseSamplerFlags(meta);
        if (flags.blur)
            return flags.clamp ? SLinearClamp : SLinearRepeat;
        return flags.clamp ? SPointClamp : SPointRepeat;
    }

    void JavaPack::CreateStatic() {
        const uint8_t whitePx[4] = {255, 255, 255, 255}, normalPx[4] = {128, 128, 255, 255},
                      blackPx[4] = {0, 0, 0, 0};
        staticTextures.clear();
        white = UploadStaticTexture("pack white", 1, 1, whitePx);
        flatNormal = UploadStaticTexture("pack normal", 1, 1, normalPx);
        blackTex = UploadStaticTexture("pack black", 1, 1, blackPx);
        noise = UploadStaticTexture("pack noise", 1, 1, whitePx);

        const int res = config.noiseTextureResolution;
        const std::vector<uint8_t> generated = jshader::GenerateNoise(res);
        if (const conduit::texture_handle t = UploadStaticTexture("pack noise", static_cast<uint32_t>(res),
                                                                   static_cast<uint32_t>(res), generated.data())) {
            noise = t;
            noiseSampler = SLinearRepeat;
        }
        if (!config.noiseTexture.empty())
            if (const conduit::texture_handle t = LoadPackTexture(config.noiseTexture)) {
                noise = t;
                noiseSampler = SamplerForPackTexture(config.noiseTexture);
            }
        for (const jshader::CustomTexture& ct : config.textures) {
            const std::string key =
                (ct.program.empty() ? ct.stage : "@" + ct.program) + ":" + CanonicalSamplerName(ct.sampler);
            if (customTextures.contains(key))
                continue;
            if (ct.raw) {
                conduit::texture_dim dim = conduit::texture_dim::tex2d;
                if (const conduit::texture_handle t = LoadRawTexture(ct, dim)) {
                    customTextures[key] = t;
                    customSamplers[key] = SamplerForPackTexture(ct.path);
                    customDims[key] = dim;
                } else {
                    Log("jshader", "texture {}: raw data {} could not be loaded", ct.sampler.c_str(), ct.path.c_str());
                }
                continue;
            }
            if (ct.path.starts_with("minecraft:") && ct.path.contains("atlas/blocks")) {
                customAtlasKeys.insert(key);
                continue;
            }
            if (const conduit::texture_handle t = LoadPackTexture(ct.path)) {
                customTextures[key] = t;
                customSamplers[key] = SamplerForPackTexture(ct.path);
            } else {
                Log("jshader", "texture {}: {} could not be loaded", ct.sampler.c_str(), ct.path.c_str());
            }
        }
    }

    std::set<std::string> JavaPack::UsageProgramNames() const {
        std::set<std::string> names;
        for (const jshader::ProgramInfo& p : jshader::StandardPrograms())
            names.insert(p.name);
        for (const char* base : {"begin", "prepare", "deferred", "composite", "shadowcomp"})
            for (const std::string& n : instance->PassChain(base))
                names.insert(n);
        names.insert("final");
        return names;
    }

    jshader::ShaderUsage JavaPack::CollectUsage() const {
        jshader::ShaderUsage total;
        for (const std::string& name : UsageProgramNames()) {
            if (!instance->ProgramExists(name))
                continue;
            const auto src = instance->Program(name);
            if (!src || !src->found)
                continue;
            total.Merge(jshader::ScanShaderText(src->vertex.text));
            total.Merge(jshader::ScanShaderText(src->fragment.text));
            for (const jshader::ExpandedSource& kernel : src->compute)
                total.Merge(jshader::ScanShaderText(kernel.text));
            for (int b : src->drawBuffers)
                if (b >= 0 && b < jshader::kMaxColorTex)
                    total.colorTex[static_cast<size_t>(b)] = true;
        }
        return total;
    }

    void JavaPack::ApplyUsage(const jshader::ShaderUsage& usage) {
        bufs[0].used = true;
        for (size_t i = 0; i < usage.colorTex.size(); i++) {
            bufs[i].used = bufs[i].used || usage.colorTex[i];
            bufs[i].asImage = bufs[i].asImage || usage.colorImage[i];
            bufs[i].used = bufs[i].used || usage.colorImage[i];
        }
        for (size_t i = 0; i < usage.shadowColor.size(); i++)
            shadowColorUsed[i] = shadowColorUsed[i] || usage.shadowColor[i];
        shadowUsed = shadowUsed || usage.shadow;
        depthTexUsed[1] = usage.depthTex1;
        depthTexUsed[2] = usage.depthTex2;
    }

    void JavaPack::CreateImplicitImages() {
        for (int i = 0; i < jshader::kMaxColorTex; i++) {
            Buffer& b = bufs[static_cast<size_t>(i)];
            const std::string name = "colorimg" + std::to_string(i);
            if (!b.asImage || imageSlotOf.contains(name))
                continue;
            if (images.size() >= kImageSlots) {
                Log("jshader", "{}: no image slot left for the implicit image", name.c_str());
                b.asImage = false;
                continue;
            }
            Image img;
            img.colorBuffer = i;
            img.format = ToFormat(config.color[static_cast<size_t>(i)].format);
            img.info.name = name;
            img.info.internalFormat = ImageQualifierOf(img.format);
            imageSlotOf[name] = static_cast<int>(images.size());
            images.push_back(std::move(img));
        }
    }

    void JavaPack::ScanUsage() {
        depthTexUsed[0] = true;
        ApplyUsage(CollectUsage());
        CreateImplicitImages();
        config.shadowEnabled = instance->ProgramExists("shadow") && instance->ProgramEnabled("shadow");
        if (config.shadowEnabled)
            shadowUsed = true;
    }

    bool JavaPack::CreateTargets(uint32_t w, uint32_t h) {
        width = w;
        height = h;
        const auto renderable = [&](jshader::BufferFormat& f, bool& linear) {
            const conduit::format_use use = gpu.Caps().format_support(ToFormat(f));
            if (gpu.Api() != conduit::api::gles && gpu.Api() != conduit::api::webgpu && use == conduit::format_use::none)
                return true;
            // WebGPU's fixed Java sampler layout declares filterable floats.
            if (gpu.Api() == conduit::api::webgpu && !conduit::has(use, conduit::format_use::sampled_linear)) {
                if (conduit::has(gpu.Caps().format_support(conduit::format::rgba16_float), conduit::format_use::sampled_linear)) {
                    Log("jshader", "WebGPU buffer format {} is not filterable; using RGBA16F", static_cast<int>(f));
                    f = jshader::BufferFormat::RGBA16F;
                    return true;
                }
                return false;
            }
            const auto choice = ChoosePackTarget(use,
                gpu.Caps().format_support(conduit::format::rgba16_float), linear,
                gpu.Api() == conduit::api::gles || gpu.Api() == conduit::api::webgpu);
            if (!choice.valid) {
                Log("jshader", "buffer format {} and RGBA16F cannot be used as sampled blendable render targets on this GPU",
                    static_cast<int>(f));
                return false;
            }
            if (choice.fallback) {
                Log("jshader", "buffer format {} is unsupported for the requested render/sampler usage; using RGBA16F",
                    static_cast<int>(f));
                f = jshader::BufferFormat::RGBA16F;
            }
            if (linear && !choice.linear)
                Log("jshader", "linear sampling unsupported for this buffer; using nearest sampling");
            linear = choice.linear;
            return true;
        };
        for (int i = 0; i < jshader::kMaxColorTex; i++) {
            const size_t index = static_cast<size_t>(i);
            if (bufs[index].used && !bufs[index].asImage &&
                !renderable(config.color[index].format, config.color[index].linear))
                return false;
        }
        for (int i = 0; i < 2; ++i)
            if (shadowColorUsed[i] && !renderable(config.shadowColorFormat[i], config.shadowColorLinear[i]))
                return false;
        constexpr conduit::texture_usage kColor =
            conduit::texture_usage::color_target | conduit::texture_usage::sampled | conduit::texture_usage::copy_src;
        for (int i = 0; i < jshader::kMaxColorTex; i++) {
            Buffer& b = bufs[static_cast<size_t>(i)];
            if (!b.used)
                continue;
            const jshader::BufferSetup& cfg = config.color[static_cast<size_t>(i)];
            b.w = cfg.fixedWidth > 0
                      ? static_cast<uint32_t>(cfg.fixedWidth)
                      : std::max(1u, static_cast<uint32_t>(static_cast<float>(w) * cfg.scaleX));
            b.h = cfg.fixedHeight > 0
                      ? static_cast<uint32_t>(cfg.fixedHeight)
                      : std::max(1u, static_cast<uint32_t>(static_cast<float>(h) * cfg.scaleY));
            if (b.asImage) {
                b.tex[0] = MakeTexture(b.w, b.h, ToFormat(cfg.format), kColor | conduit::texture_usage::storage,
                                       "pack color (image)");
                if (!b.tex[0])
                    return false;
                b.tex[1] = b.tex[0];
            } else {
                for (auto& k : b.tex) {
                    k = MakeTexture(b.w, b.h, ToFormat(cfg.format), kColor, "pack color");
                    if (!k)
                        return false;
                }
            }
            b.cur = 0;
        }
        constexpr conduit::texture_usage kDepth = conduit::texture_usage::depth_target | conduit::texture_usage::sampled |
                                             conduit::texture_usage::copy_src | conduit::texture_usage::copy_dst;
        for (size_t i = 0; i < 3; ++i) {
            if (i && !depthTexUsed[i])
                continue;
            depth[i] = MakeTexture(w, h, conduit::format::d32_float, kDepth, "pack depth");
            if (!depth[i])
                return false;
        }
        if (shadowUsed) {
            const uint32_t res = static_cast<uint32_t>(config.shadowMapResolution);
            shadowDepth = MakeTexture(res, res, conduit::format::d32_float, kDepth, "pack shadow depth");
            shadowDepthNoTranslucents =
                MakeTexture(res, res, conduit::format::d32_float, kDepth, "pack shadow depth (no translucents)");
            for (int i = 0; i < 2; i++)
                if (shadowColorUsed[i])
                    shadowColor[i] = MakeTexture(res, res, ToFormat(config.shadowColorFormat[i]),
                                                 kColor | conduit::texture_usage::copy_dst, "pack shadow color");
            if (!shadowDepth || (gpu.Api() == conduit::api::webgpu && !shadowDepthNoTranslucents))
                return false;
        }
        for (Image& img : images)
            if (img.colorBuffer >= 0) {
                const Buffer& b = bufs[static_cast<size_t>(img.colorBuffer)];
                img.tex = b.tex[0];
                img.w = b.w;
                img.h = b.h;
                img.d = 1;
            }
        return gpu.Api() == conduit::api::webgpu || CreateStorage();
    }

    void JavaPack::DestroyTargets() {
        conduit::device& dev = gpu.Dev();
        for (auto& kv : groups)
            dev.destroy(kv.second);
        groups.clear();
        recentGroups.clear();
        std::vector<conduit::texture_handle> keep;
        for (conduit::texture_handle t : owned) {
            bool persistent = t == white || t == flatNormal || t == blackTex || t == noise ||
                              std::ranges::find(staticTextures, t) != staticTextures.end();
            for (auto& kv : customTextures)
                persistent = persistent || kv.second == t;
            if (persistent) {
                keep.push_back(t);
            } else {
                gpu.DestroyTexture(t);
            }
        }
        owned = keep;
        for (auto& kv : imageGroups)
            dev.destroy(kv.second);
        imageGroups.clear();
        if (bufferGroup)
            dev.destroy(bufferGroup);
        bufferGroup = {};
        for (conduit::buffer_handle& b : ssbo)
            if (b) {
                dev.destroy(b);
                b = {};
            }
        for (conduit::buffer_handle* b : {&dummySsbo, &zeroBuffer})
            if (*b) {
                dev.destroy(*b);
                *b = {};
            }
        zeroBytes = 0;
        for (Image& img : images)
            img.tex = {};
        dummyStorage = {};
        for (Buffer& b : bufs)
            b.tex[0] = b.tex[1] = {};
        depth[0] = depth[1] = depth[2] = {};
        shadowDepth = {};
        shadowDepthNoTranslucents = {};
        shadowCleared = false;
        tracker.ForgetShadow();
        shadowReuse = false;
        shadowPartial = shadowCacheValid = false;
        shadowCacheDepth = shadowCacheColor[0] = shadowCacheColor[1] = {};
        feedback.clear();
        shadowColor[0] = shadowColor[1] = {};
    }

    std::vector<std::string> JavaPack::ExtraFeatures() const {

        const conduit::api api = gpu.Api();
        if (api == conduit::api::vulkan || api == conduit::api::d3d12 || api == conduit::api::metal)
            return {"CUSTOM_IMAGES", "COMPUTE_SHADERS", "SSBO"};
        return {};
    }

    namespace {
        const char* VendorName(uint32_t vendorId, const std::string& adapterName) {
            switch (vendorId) {
            case 0x10DE: return "NVIDIA Corporation";
            case 0x1002: return "AMD";
            case 0x8086: return "Intel";
            case 0x106B: return "Apple";
            default: return adapterName.c_str();
            }
        }

        bool SupportedBackend(conduit::api api) {
            return api == conduit::api::vulkan || api == conduit::api::d3d12 || api == conduit::api::d3d11 ||
                   api == conduit::api::metal || api == conduit::api::gles ||
                   (api == conduit::api::webgpu && jshader::WebGpuTranslatorAvailable());
        }

        int WorkerCount() {
            return static_cast<int>(WorkerOverride(std::getenv("PERLIN_SHADER_THREADS"),
                                                   DefaultRenderWorkers().assets, 1, 16));
        }

        class LoadTimer {
        public:
            void Lap(const char* what) const {
                if (!enabled)
                    return;
                const auto elapsed = std::chrono::steady_clock::now() - start;
                std::fprintf(stderr, "[jshader] load %s: %lld ms\n", what,
                             static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count()));
            }

        private:
            std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
            bool enabled = std::getenv("JSHADER_TRACE") != nullptr;
        };
    }

    bool JavaPack::Fail(std::string& error, std::string message) {
        error = std::move(message);
        lastError = error;
        return false;
    }

    bool JavaPack::OpenInstance(const Config& cfg, std::string& error) {
        auto source = jshader::OpenPack(cfg.path);
        if (!source)
            return Fail(error, "could not open shader pack '" + cfg.path + "'");
        path = cfg.path;
        blockName = cfg.blockName;
        blockEmission = cfg.blockEmission;
        jshader::EngineEnvironment env;
        const conduit::adapter_info& adapter = gpu.Dev().caps().adapter;
        env.renderer = adapter.name;
        env.vendor = VendorName(adapter.vendor_id, adapter.name);
        env.features = jshader::BaseFeatureFlags();
        for (const std::string& f : ExtraFeatures())
            env.features.insert(f);
        instance = std::make_shared<jshader::ShaderPackInstance>(
            std::shared_ptr<jshader::PackSource>(std::move(source)), cfg.options,
            jshader::EngineMacros(260300, false, env));
        if (!instance->MissingFeatures().empty())
            return Fail(error, instance->FirstError());
        return true;
    }

    void JavaPack::ResetShadowState(const Config& cfg) {
        shadowResPatch = 0;
        shadowInterval = std::clamp(cfg.shadowInterval, 1, 4);
        shadowSkipState = -1;
        prepassState = -1;
        tracker.ForgetShadow();
        shadowReuse = false;
        shadowCacheOn = cfg.shadowCache;
        shadowPartial = shadowCacheValid = false;
        if (cfg.shadowResolutionLimit >= 128 && config.shadowMapResolution > cfg.shadowResolutionLimit) {
            Log("jshader", "shadow map {} capped to {} for this gpu and shadow quality", config.shadowMapResolution,
                cfg.shadowResolutionLimit);
            config.shadowMapResolution = cfg.shadowResolutionLimit;
            shadowResPatch = cfg.shadowResolutionLimit;
        }
    }

    bool JavaPack::EnsurePlaceholderImage(const std::string& name, const std::string& type, const std::string& format) {
        if (imageSlotOf.contains(name))
            return true;
        if (images.size() >= 31)
            return false;
        Image img;
        img.info.name = name;
        img.info.clear = true;
        img.info.relative = false;
        img.info.dims = type.contains("3D") ? 3 : 2;
        img.info.width = img.info.height = img.info.depth = 1;
        std::string internal = format;
        if (internal.empty())
            internal = type.starts_with("uimage") ? "r32ui" : type.starts_with("iimage") ? "r32i" : "rgba16f";
        img.info.internalFormat = internal;
        img.format = ImageFormat(internal, img.integer);
        if (img.format == conduit::format::unknown)
            img.format = ImageFormat(type.starts_with("uimage") ? "r32ui" : type.starts_with("iimage") ? "r32i" : "rgba16f",
                                     img.integer);
        img.dim = img.info.dims == 3 ? conduit::texture_dim::tex3d : conduit::texture_dim::tex2d;
        conduit::texture_desc td;
        td.dim = img.dim;
        td.format = img.format;
        td.width = td.height = 1;
        td.depth_or_layers = 1;
        td.usage = conduit::texture_usage::sampled | conduit::texture_usage::storage | conduit::texture_usage::copy_dst;
        td.name = name.c_str();
        img.tex = gpu.Dev().create_texture(td);
        if (!img.tex)
            return false;
        gpu.SetState(img.tex, conduit::state::undefined);
        owned.push_back(img.tex);
        Log("jshader", "image {} is used by the pack but not declared for these settings; using a 1x1 placeholder",
            name.c_str());
        imageSlotOf[name] = static_cast<int>(images.size());
        images.push_back(std::move(img));
        return true;
    }

    void JavaPack::PlaceholdersForUndeclaredImages(const std::string& text) {
        for (const jshader::glsl::ImageDecl& decl : jshader::glsl::FindImageDeclarations(text)) {
            if (imageSlotOf.contains(decl.name))
                continue;
            std::string format = decl.layoutFirst;
            if (format == "binding" || format == "set" || format == "location")
                format.clear();
            EnsurePlaceholderImage(decl.name, decl.type, format);
        }
    }

    void JavaPack::RegisterConfiguredImages() {
        images.clear();
        imageSlotOf.clear();
        imageSamplerOf.clear();
        for (const jshader::CustomImage& info : config.images) {
            Image img;
            img.info = info;
            {
                const std::string q = jshader::ImageFormatQualifier(info.internalFormat);
                if (q == "rgba16i" || q == "rgba8i")
                    img.info.internalFormat = "rgba32i";
                else if (q == "rgba16ui" || q == "rgba8ui")
                    img.info.internalFormat = "rgba32ui";
                else if (q == "rg16i" || q == "rg8i")
                    img.info.internalFormat = "rg32i";
                else if (q == "rg16ui" || q == "rg8ui")
                    img.info.internalFormat = "rg32ui";
            }
            img.format = ImageFormat(img.info.internalFormat, img.integer);
            img.dim = info.dims == 3 ? conduit::texture_dim::tex3d : conduit::texture_dim::tex2d;
            if (img.format == conduit::format::unknown || info.dims == 1) {
                Log("jshader", "image {}: format {} / {}D is not supported", info.name.c_str(),
                    info.internalFormat.c_str(), info.dims);
                continue;
            }
            const int slot = static_cast<int>(images.size());
            imageSlotOf[info.name] = slot;
            if (!info.sampler.empty())
                imageSamplerOf[info.sampler] = slot;
            images.push_back(std::move(img));
        }
    }

    bool JavaPack::Load(const Config& cfg, std::string& error) {
        alphaCache.clear();
        const conduit::api api = gpu.Api();
        if (!SupportedBackend(api))
            return Fail(error, std::string("Java shader packs need the Vulkan, Direct3D 12, Direct3D 11, Metal, OpenGL ES or browser WebGPU (with shader translator) "
                                           "renderer (this one is ") +
                                   conduit::api_name(api) + ")");
        const LoadTimer timer;
        if (!OpenInstance(cfg, error))
            return false;
        timer.Lap("opened");
        instance->SetDimension(cfg.dimension);
        noSkyLight = cfg.dimension != "world0";
        name = instance->Name().empty() ? cfg.path : instance->Name();
        config = jshader::ParsePipelineConfig(*instance);
        ResetShadowState(cfg);
        timer.Lap("parsed config");

        RegisterConfiguredImages();
        setupDone = false;
        for (const std::string& problem : custom.Load(config.customUniformProps))
            Log("jshader", "custom uniform: {}", problem.c_str());
        table.SetCustom(&custom);
        if (api == conduit::api::webgpu) {
            // Keep the translator off the presentation thread, limit its memory
            // footprint and reject unsupported stages before switching renderers.
            if (!config.images.empty() || !config.bufferObjects.empty())
                return Fail(error, "WebGPU Java shaders do not support custom images or SSBOs yet");
            for (const auto& tex : config.textures)
                if (tex.sampler.starts_with("depthtex") || tex.sampler.starts_with("shadowtex") ||
                    tex.sampler == "gdepthtex" || tex.sampler == "shadow" || tex.sampler == "watershadow")
                    return Fail(error, "WebGPU Java shaders cannot override depth samplers with custom textures yet");
            for (const std::string& program : UsageProgramNames()) {
                if (!instance->ProgramExists(program) || !instance->ProgramEnabled(program)) continue;
                const auto src = instance->Program(program);
                if (src && (!src->compute.empty() || !src->geometry.text.empty()))
                    return Fail(error, program + ": WebGPU Java shaders do not support compute/geometry stages yet");
            }
            for (const std::string& program : instance->PassChain("setup"))
                if (instance->ProgramEnabled(program))
                    return Fail(error, "WebGPU Java shader setup stages are not supported yet");
        }
        pool.Start(api == conduit::api::webgpu ? std::min(2, WorkerCount()) : WorkerCount());
        if (!CreateLayouts())
            return Fail(error, "could not create the shader pack's bind layouts");
        timer.Lap("layouts");
        ScanUsage();
        if (api == conduit::api::webgpu && !images.empty())
            return Fail(error, "WebGPU Java shaders do not support storage images yet");
        timer.Lap("scanned");
        CreateStatic();
        timer.Lap("static");
        BuildBlockMap();
        timer.Lap("blocks");
        return true;
    }

    bool JavaPack::IsFullscreenPass(const std::string& progName) {
        static constexpr const char* kPassPrefixes[] = {"composite", "deferred",   "prepare", "final",
                                                        "begin",     "shadowcomp", "setup"};
        for (const char* prefix : kPassPrefixes)
            if (progName.starts_with(prefix))
                return true;
        return false;
    }

    std::string JavaPack::KeyFor(const std::string& n, bool toBackbuffer) const {
        return n + (toBackbuffer ? "#B" : "#O");
    }

    JavaPack::SamplerBind JavaPack::ResolveSampler(const jshader::RhiSampler& s) {
        SamplerBind b;
        b.slot = s.slot;
        b.shadow = s.shadow;
        b.name = s.name;
        const std::string& n = s.name;
        const auto numeric = [&](const char* prefix, int& out) {
            const size_t len = std::strlen(prefix);
            if (n.compare(0, len, prefix) != 0 || n.size() == len)
                return false;
            for (size_t i = len; i < n.size(); i++)
                if (!std::isdigit(static_cast<unsigned char>(n[i])))
                    return false;
            out = std::atoi(n.c_str() + len);
            return true;
        };
        int idx = 0;

        for (const std::string& prefix : {"@" + resolvingProgram, resolvingStage, std::string("*")})
            if (customAtlasKeys.contains(prefix + ":" + CanonicalSamplerName(n))) {
                b.kind = Kind::Atlas;
                return b;
            }
        if (const std::string key = "*:" + n; customTextures.contains(key)) {
            b.kind = Kind::Custom;
            b.customKey = key;
            return b;
        }
        if (const std::string key = "@" + resolvingProgram + ":" + CanonicalSamplerName(n); customTextures.contains(key)) {
            b.kind = Kind::Custom;
            b.customKey = key;
            return b;
        }
        if (const std::string key = resolvingStage + ":" + CanonicalSamplerName(n);
            customTextures.contains(key) && !(resolvingChain && CanonicalSamplerName(n) == "colortex0")) {
            b.kind = Kind::Custom;
            b.customKey = key;
            return b;
        }
        if (numeric("colortex", idx) && idx < jshader::kMaxColorTex) {
            b.kind = Kind::Color;
            b.index = idx;
        } else if (n == "gcolor") {
            b.kind = resolvingFullscreen ? Kind::Color : Kind::Atlas;
            b.index = 0;
        } else if (n == "gdepth") {
            b.kind = Kind::Color;
            b.index = 1;
        } else if (n.starts_with("gaux") && n.size() == 5 && n[4] >= '1' && n[4] <= '4') {
            b.kind = Kind::Color;
            b.index = 3 + (n[4] - '0');
        } else if (n == "depthtex0" || n == "gdepthtex") {
            b.kind = Kind::Depth;
            b.index = 0;
        } else if (n == "depthtex1") {
            b.kind = Kind::Depth;
            b.index = 1;
        } else if (n == "depthtex2") {
            b.kind = Kind::Depth;
            b.index = 2;
        } else if (n == "shadowtex0" || n == "shadowtex0HW" || n == "watershadow") {
            b.kind = Kind::ShadowDepth;
            b.index = 0;
        } else if (n == "shadowtex1" || n == "shadowtex1HW") {
            b.kind = Kind::ShadowDepth;
            b.index = 1;
        } else if (n == "shadow") {

            b.kind = Kind::ShadowDepth;
            b.index = resolvingWaterShadow ? 1 : 0;
        } else if (n == "shadowcolor0" || n == "shadowcolor") {
            b.kind = Kind::ShadowColor;
            b.index = 0;
        } else if (n == "shadowcolor1") {
            b.kind = Kind::ShadowColor;
            b.index = 1;
        } else if (n == "noisetex")
            b.kind = Kind::Noise;
        else if (n == "gtexture" || n == "tex" || n == "texture" || n == "iris_texture")
            b.kind = Kind::Atlas;
        else if (n == "lightmap" || n == "iris_lightmap")
            b.kind = Kind::Lightmap;
        else if (n == "normals")
            b.kind = Kind::Normals;
        else if (n == "specular")
            b.kind = Kind::Specular;
        else if (n == "iris_overlay")
            b.kind = Kind::Overlay;
        else if (const auto img = imageSamplerOf.find(n); img != imageSamplerOf.end()) {
            b.kind = Kind::Image;
            b.index = img->second;
        } else
            b.kind = Kind::Dummy;

        if (resolvingFullscreen && (b.kind == Kind::Atlas || b.kind == Kind::Dummy)) {
            b.kind = Kind::Color;
            b.index = 0;
        }
        return b;
    }

    std::vector<JavaPack::SamplerBind> JavaPack::ResolveAll(const std::string& progName,
                                                            const std::vector<jshader::RhiSampler>& samplerList) {
        resolvingWaterShadow = false;
        resolvingStage = TextureStageOf(progName);
        resolvingProgram = progName;
        resolvingChain = resolvingStage == "composite" && progName != "composite";
        resolvingFullscreen = IsFullscreenPass(progName);
        for (const jshader::RhiSampler& s : samplerList)
            resolvingWaterShadow = resolvingWaterShadow || s.name == "watershadow";
        std::vector<SamplerBind> out;
        for (const jshader::RhiSampler& s : samplerList)
            out.push_back(ResolveSampler(s));
        return out;
    }

    void JavaPack::FillProgramResources(Program& p, const std::string& progName,
                                        const std::vector<jshader::RhiSampler>& samplerList,
                                        const std::vector<std::string>& imageNames,
                                        const std::vector<jshader::UniformDecl>& uniforms, int regs) {
        p.regs = regs;
        resolvingWaterShadow = false;
        resolvingStage = TextureStageOf(progName);
        resolvingProgram = progName;
        resolvingChain = resolvingStage == "composite" && progName != "composite";
        resolvingFullscreen = IsFullscreenPass(progName);
        for (const jshader::RhiSampler& s : samplerList)
            resolvingWaterShadow = resolvingWaterShadow || s.name == "watershadow";
        for (const jshader::RhiSampler& s : samplerList) {
            if (s.slot >= static_cast<int>(kTextureSlots)) {
                Log("jshader", "{}: sampler '{}' needs slot {} (only {} exist)", progName.c_str(),
                    s.name.c_str(), s.slot, kTextureSlots);
                p.valid = false;
                continue;
            }
            p.samplers.push_back(ResolveSampler(s));
        }
        for (const std::string& img : imageNames) {
            const auto it = imageSlotOf.find(img);
            if (it == imageSlotOf.end()) {
                Log("jshader", "{}: image '{}' has no texture", progName.c_str(), img.c_str());
                p.valid = false;
                continue;
            }
            p.imageSlots.push_back(it->second);
            p.imageMask |= 1u << it->second;
        }
        if (p.regs > 256) {
            Log("jshader", "{}: {} uniform registers (limit 256)", progName.c_str(), p.regs);
            p.valid = false;
        }
        for (const jshader::UniformDecl& d : uniforms) {
            UniformSlot slot;
            slot.decl = d;
            slot.known = table.Known(d.name);
            static const std::set<std::string> perDraw = {"entityColor",   "entityId",
                                                          "blockEntityId", "currentRenderedItemId",
                                                          "renderStage",   "alphaTestRef",
                                                          "modelViewMatrix", "modelViewMatrixInverse",
                                                          "projectionMatrix", "projectionMatrixInverse",
                                                          "normalMatrix",  "textureMatrix"};
            slot.perDraw = d.name.starts_with("iris_") || perDraw.contains(d.name);
            if (!slot.known && loggedMissing.insert(progName + ":" + d.name).second)
                Log("jshader", "{}: unknown uniform '{}' (left at 0)", progName.c_str(), d.name.c_str());
            p.anyPerDraw = p.anyPerDraw || slot.perDraw;
            (slot.perDraw ? p.drawSlots : p.frameSlots).push_back(std::move(slot));
        }
        p.frameRegs.assign(static_cast<size_t>(std::max(1, p.regs)) * 4, 0.0f);
        p.drawRegs = p.frameRegs;
    }

    JavaPack::Program* JavaPack::Finish(const std::string& key, const std::string& progName,
                                        const Converted& c, std::shared_ptr<jshader::ProgramSource> source) {
        auto p = std::make_unique<Program>();
        p->source = std::move(source);
        const jshader::RhiProgram& rp = c.program;
        const conduit::shader_format format = rp.kind == jshader::RhiShaderKind::SpirV  ? conduit::shader_format::spirv
                                         : rp.kind == jshader::RhiShaderKind::Dxbc ? conduit::shader_format::dxbc
                                         : rp.kind == jshader::RhiShaderKind::Wgsl ? conduit::shader_format::wgsl
                                         : rp.kind == jshader::RhiShaderKind::Msl  ? conduit::shader_format::msl
                                                                                   : conduit::shader_format::hlsl;
        conduit::shader_desc sd;
        sd.format = format;
        sd.name = progName.c_str();
        if (format == conduit::shader_format::msl)
            sd.entry = "main0";
        std::vector<uint8_t> vsCode = rp.vertex, fsCode = rp.fragment;

        static const char* viaHlsl = std::getenv("JSHADER_VIA_HLSL");
        const bool d3d11Samplers = gpu.Api() == conduit::api::d3d11 || (viaHlsl && std::string(viaHlsl) == "11");
        if (format == conduit::shader_format::hlsl && d3d11Samplers) {
            const std::vector<SamplerBind> binds = ResolveAll(progName, rp.samplers);
            for (std::vector<uint8_t>* code : {&vsCode, &fsCode}) {
                const std::string merged = MergeHlslSamplers(std::string(code->begin(), code->end()), binds);
                code->assign(merged.begin(), merged.end());
            }
        }
        sd.stage = conduit::shader_stage::vertex;
        sd.code = vsCode;
        p->vs = gpu.Dev().create_shader(sd);
        sd.stage = conduit::shader_stage::fragment;
        sd.code = fsCode;
        p->fs = gpu.Dev().create_shader(sd);
        p->valid = p->vs && p->fs;
        for (const std::string& img : rp.images)
            if (!imageSlotOf.contains(img))
                for (const jshader::StageResult* stage : {&c.transform.vertex, &c.transform.fragment})
                    for (const jshader::SamplerDecl& s : stage->samplers)
                        if (s.image && s.name == img)
                            EnsurePlaceholderImage(img, s.type, s.imageFormat);
        FillProgramResources(*p, progName, rp.samplers, rp.images, c.transform.uniforms, rp.uniformRegs);
        int maxLoc = -1;
        for (int l : c.transform.fragment.drawBuffers)
            maxLoc = std::max(maxLoc, l);
        const std::vector<int> none;
        const std::vector<int>& tag = p->source ? p->source->drawBuffers : none;
        for (int l = 0; l <= maxLoc; l++)
            p->attachments.push_back(l < static_cast<int>(tag.size()) ? tag[static_cast<size_t>(l)] : l);
        for (int l : c.transform.fragment.silentOutputs)
            if (l >= 0 && l < 32)
                p->silentMask |= 1u << l;
        Program* raw = p.get();
        programs[key] = std::move(p);
        return raw;
    }

    std::string JavaPack::AlphaFor(const std::string& progName, float defaultRef) const {

        char keyBuf[16];
        std::snprintf(keyBuf, sizeof(keyBuf), "|%g", static_cast<double>(defaultRef));
        std::string cacheKey = progName + keyBuf;
        if (auto it = alphaCache.find(cacheKey); it != alphaCache.end())
            return it->second;
        std::string result = ComputeAlpha(progName, defaultRef);
        alphaCache.emplace(std::move(cacheKey), result);
        return result;
    }

    std::string JavaPack::ComputeAlpha(const std::string& progName, float defaultRef) const {

        const jshader::ProgramConfig* pc = nullptr;
        if (instance) {
            if (auto src = instance->Program(progName); src && src->found && !src->sourceName.empty())
                pc = config.Find(src->sourceName);
        }
        if (!pc)
            pc = config.Find(progName);
        if (pc && pc->alpha.set) {
            if (pc->alpha.off)
                return {};
            char ref[32];
            std::snprintf(ref, sizeof(ref), "%.9g", static_cast<double>(pc->alpha.ref));
            switch (pc->alpha.func) {
            case 0x200:
                return "< -1.0e30";
            case 0x201:
                return std::string("< ") + ref;
            case 0x202:
                return std::string("== ") + ref;
            case 0x203:
                return std::string("<= ") + ref;
            case 0x205:
                return std::string("!= ") + ref;
            case 0x206:
                return std::string(">= ") + ref;
            case 0x207:
                return {};
            default:
                return std::string("> ") + ref;
            }
        }
        if (defaultRef < 0.0f)
            return {};
        char ref[32];
        std::snprintf(ref, sizeof(ref), "%.9g", static_cast<double>(defaultRef));
        return std::string("> ") + ref;
    }

    JavaPack::Program* JavaPack::GetProgram(const std::string& progName, bool toBackbuffer,
                                            const jshader::ExpandedSource* vs,
                                            const jshader::ExpandedSource* fs, conduit::format,
                                            const std::string& alpha) {
        static const char* const skip = std::getenv("JSHADER_SKIP");
        if (skip && (" " + std::string(skip) + " ").contains(" " + progName + " "))
            return nullptr;
        const std::string key = KeyFor(progName, toBackbuffer) + (alpha.empty() ? "" : "@" + alpha);
        const auto ready = programs.find(key);
        if (ready != programs.end())
            return ready->second->valid ? ready->second.get() : nullptr;
        std::shared_ptr<jshader::ProgramSource> source;
        if (!vs) {
            source = instance->Program(progName);
            if (!source || !source->found) {
                programs[key] = std::make_unique<Program>();
                return nullptr;
            }
        }
        auto it = pending.find(key);
        if (it == pending.end()) {
            jshader::ExpandedSource vertex, fragment;
            if (vs) {
                vertex = *vs;
                fragment = *fs;
            } else {
                vertex = source->vertex;
                fragment = source->fragment;
            }
            if (shadowResPatch > 0) {
                PatchShadowResolution(vertex.text, shadowResPatch);
                PatchShadowResolution(fragment.text, shadowResPatch);
            }
            jshader::TransformOptions opts;
            opts.macros = instance->EngineMacros();
            opts.preprocess = jshader::PreprocessGlsl;

            opts.availableAttribs = IsFullscreenPass(progName) ? jshader::AttribBit(jshader::kAttribPosition) |
                                                                     jshader::AttribBit(jshader::kAttribTexCoord0)
                                                               : AttribMask();
            opts.zeroToOneDepth = true;
            opts.splitSamplers = true;
            opts.alphaTest = alpha;
            opts.dynamicLights = progName.starts_with("gbuffers") && !progName.starts_with("gbuffers_sky") && !progName.starts_with("gbuffers_hand");
            opts.explicitLod = !progName.starts_with("gbuffers") && !progName.starts_with("shadow") &&
                               !progName.starts_with("hand") && !progName.starts_with("entity");

            opts.flipVertexY = !toBackbuffer;
            opts.flipFragCoordY = toBackbuffer;
            PlaceholdersForUndeclaredImages(vertex.text);
            PlaceholdersForUndeclaredImages(fragment.text);
            for (const auto& [imgName, slot] : imageSlotOf) {
                opts.imageSlots[imgName] = slot;
                opts.imageFormats[imgName] =
                    jshader::ImageFormatQualifier(images[static_cast<size_t>(slot)].info.internalFormat);
            }
            const conduit::api api = gpu.Api();
            const jshader::RhiShaderKind kind = (api == conduit::api::vulkan || api == conduit::api::gles) ? jshader::RhiShaderKind::SpirV
                                                : api == conduit::api::d3d12 ? jshader::RhiShaderKind::Dxbc
                                                : api == conduit::api::webgpu ? jshader::RhiShaderKind::Wgsl
                                                : api == conduit::api::metal ? jshader::RhiShaderKind::Msl
                                                                         : jshader::RhiShaderKind::Hlsl;
            const jshader::RhiShaderKind kindUsed = api != conduit::api::webgpu && (std::getenv("JSHADER_FORCE_HLSL") || std::getenv("JSHADER_VIA_HLSL"))
                                                        ? jshader::RhiShaderKind::Hlsl
                                                        : kind;
            const jshader::DxbcCompiler dxbc = jshader::SystemDxbcCompiler();
            const std::filesystem::path cacheFile =
                program_cache::PathFor(vertex, fragment, opts, static_cast<int>(kindUsed));

            std::map<std::string, std::string> viaKeys;
            static const char* viaHlslEnv = std::getenv("JSHADER_VIA_HLSL");
            const bool via = viaHlslEnv && gpu.Api() == conduit::api::vulkan;
            if (via && std::string(viaHlslEnv) == "11") {
                std::vector<jshader::RhiSampler> names;
                const auto add = [&](const std::string& n) {
                    for (bool sh : {false, true}) {
                        jshader::RhiSampler r;
                        r.name = n;
                        r.shadow = sh;
                        names.push_back(r);
                    }
                };
                for (int i = 0; i < 16; i++)
                    add("colortex" + std::to_string(i));
                for (const char* n : {"gcolor", "gdepth", "gnormal", "composite", "gaux1", "gaux2", "gaux3", "gaux4",
                                      "depthtex0", "depthtex1", "depthtex2", "gdepthtex", "shadowtex0", "shadowtex1",
                                      "shadow", "watershadow", "shadowcolor", "shadowcolor0", "shadowcolor1",
                                      "noisetex", "tex", "texture", "gtexture", "lightmap", "normals", "specular"})
                    add(n);
                for (const auto& [k, v] : customTextures)
                    add(k.substr(k.find(':') + 1));
                const std::vector<SamplerBind> binds = ResolveAll(progName, names);
                for (const SamplerBind& b : binds)
                    viaKeys[(b.shadow ? "S:" : "P:") + b.name] =
                        b.kind == Kind::Atlas ? std::string("atlas") : std::to_string(ChooseSampler(b));
            }
            auto fut = pool.Submit([vertex = std::move(vertex), fragment = std::move(fragment), opts,
                                    kind = kindUsed, dxbc, cacheFile, via, viaKeys]() {
                auto c = std::make_shared<Converted>();
                if (auto cached = via ? std::nullopt : program_cache::Load(cacheFile)) {
                    c->transform.uniforms = std::move(cached->uniforms);
                    c->transform.fragment.drawBuffers = std::move(cached->drawBuffers);
                    c->transform.fragment.silentOutputs = std::move(cached->silentOutputs);
                    c->program.ok = true;
                    c->program.kind = kind;
                    c->program.vertex = std::move(cached->vertex);
                    c->program.fragment = std::move(cached->fragment);
                    c->program.samplers = std::move(cached->samplers);
                    c->program.images = std::move(cached->images);
                    c->transform.fragment.samplers = std::move(cached->imageDecls);
                    c->program.uniformRegs = cached->uniformRegs;
                    c->ok = true;
                    if (std::getenv("JSHADER_TRACE"))
                        std::fprintf(stderr, "[jshader] program loaded from the cache\n");
                    return c;
                }
                c->transform = jshader::TransformProgram(vertex, fragment, opts);
                if (!c->transform.ok()) {
                    c->error =
                        c->transform.vertex.ok ? c->transform.fragment.error : c->transform.vertex.error;
                    return c;
                }
                c->program = jshader::BuildRhiProgram(c->transform, kind, dxbc);
                c->ok = c->program.ok;
                if (via && c->ok) {
                    for (auto [code, stage] : {std::pair{&c->program.vertex, jshader::Stage::Vertex},
                                               std::pair{&c->program.fragment, jshader::Stage::Fragment}}) {
                        std::string text(code->begin(), code->end());
                        if (!viaKeys.empty()) {
                            const std::string plain = jshader::MergeHlslSamplers(text, [&](const std::string& t, bool cmp) {
                                const auto it = viaKeys.find((cmp ? "S:" : "P:") + t);
                                return it != viaKeys.end() ? it->second : std::string();
                            });
                            text = plain;
                        }
                        std::vector<uint32_t> spirv;
                        std::string log;
                        if (!jshader::HlslToSpirv(text, stage, spirv, log)) {
                            c->ok = false;
                            c->error = "hlsl for vulkan: " + log.substr(0, 800);
                            break;
                        }
                        code->assign(reinterpret_cast<const uint8_t*>(spirv.data()),
                                     reinterpret_cast<const uint8_t*>(spirv.data() + spirv.size()));
                    }
                    c->program.kind = jshader::RhiShaderKind::SpirV;
                }
                if (const char* dumpName = std::getenv("JSHADER_DUMP_HLSL")) {

                    const std::string base = dumpName;
                    std::ofstream(base + std::to_string(std::hash<std::string>()(fragment.text)) + ".ps.hlsl")
                        << c->program.fragmentSource;
                    std::ofstream(base + std::to_string(std::hash<std::string>()(fragment.text)) + ".vs.hlsl")
                        << c->program.vertexSource;
                }
                if (!c->ok) {
                    c->error = c->program.error;
                } else if (!via) {
                    program_cache::Program save;
                    save.uniforms = c->transform.uniforms;
                    save.drawBuffers = c->transform.fragment.drawBuffers;
                    save.silentOutputs = c->transform.fragment.silentOutputs;
                    save.samplers = c->program.samplers;
                    save.images = c->program.images;
                    for (const jshader::StageResult* stage : {&c->transform.vertex, &c->transform.fragment})
                        for (const jshader::SamplerDecl& s : stage->samplers)
                            if (s.image)
                                save.imageDecls.push_back(s);
                    save.uniformRegs = c->program.uniformRegs;
                    save.vertex = c->program.vertex;
                    save.fragment = c->program.fragment;
                    program_cache::Store(cacheFile, save);
                }
                return c;
            });
            it = pending.emplace(key, fut).first;
        }
        if (it->second.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            return nullptr;
        std::shared_ptr<Converted> c = it->second.get();
        if (!c->ok) {
            Log("jshader", "program {} failed: {}", progName, c->error.substr(0, 1500));
            if (const char* dump = std::getenv("JSHADER_DUMP"))
                if (progName == dump)
                    std::fprintf(stderr, "---- %s vertex (failed)\n%s\n---- fragment (failed)\n%s\n",
                                 progName.c_str(), c->transform.vertex.glsl.c_str(),
                                 c->transform.fragment.glsl.c_str());
            lastError = c->error;
            programs[key] = std::make_unique<Program>();
            return nullptr;
        }
        if (const char* dump = std::getenv("JSHADER_DUMP"))
            if (progName == dump)
                std::fprintf(stderr, "---- %s vertex\n%s\n---- fragment\n%s\n", progName.c_str(),
                             c->transform.vertex.glsl.c_str(), c->transform.fragment.glsl.c_str());
        Program* p = Finish(key, progName, *c, source);

        if (const size_t sp = alpha.find(' '); sp != std::string::npos)
            p->alphaRef = static_cast<float>(std::atof(alpha.c_str() + sp + 1));
        if (!p->valid) {
            if (gpu.Api() == conduit::api::webgpu) lastError = progName + ": could not create WGSL shader modules";
            Log("jshader", "program {} could not be created on this device", progName.c_str());
            return nullptr;
        }
        return p;
    }

    int JavaPack::WarmUp() {

        struct Want {
            const char* name;
            float alpha;
            bool back;
        };
        std::vector<Want> wants = {
            {"gbuffers_terrain_solid", -1.0f, false},
            {"gbuffers_terrain_cutout", 0.5f, false},
            {"gbuffers_water", 0.0001f, false},
            {"gbuffers_skybasic", -1.0f, false},
            {"gbuffers_skytextured", -1.0f, false},
            {"gbuffers_entities", -1.0f, false},
            {"gbuffers_entities", 0.1f, false},
            {"gbuffers_hand", 0.1f, false},
            {"gbuffers_entities_translucent", 0.1f, false},
            {"gbuffers_hand_water", 0.1f, false},
            {"gbuffers_spidereyes", 0.0001f, false},
            {"gbuffers_particles", 0.1f, false},
            {"gbuffers_particles_translucent", 0.1f, false},
            {"gbuffers_weather", 0.1f, false},
            {"gbuffers_block", 0.1f, false},
            {"gbuffers_block_translucent", 0.1f, false},
            {"gbuffers_damagedblock", 0.1f, false},
            {"gbuffers_armor_glint", 0.0001f, false},
            {"gbuffers_clouds", 0.1f, false},
            {"gbuffers_line", -1.0f, false},
            {"gbuffers_lightning", -1.0f, false},
        };
        if (config.shadowEnabled)
            for (const Want& w : std::initializer_list<Want>{{"shadow_solid", -1.0f, false},
                                                             {"shadow_cutout", 0.5f, false},
                                                             {"shadow_water", -1.0f, false},
                                                             {"shadow_entities", 0.1f, false},
                                                             {"shadow_block", 0.1f, false}})
                wants.push_back(w);
        std::vector<std::string> passNames;
        for (const char* base : {"begin", "prepare", "deferred", "composite", "shadowcomp"})
            for (const std::string& n : instance->PassChain(base))
                if (instance->ProgramEnabled(n) &&
                    (std::string(base) != "shadowcomp" || config.shadowEnabled))
                    passNames.push_back(n);
        for (const std::string& n : passNames)
            wants.push_back({n.c_str(), -2.0f, false});
        wants.push_back({"final", -2.0f, true});

        const auto started = std::chrono::steady_clock::now();
        int remaining = 0, done = 0, total = 0;
        std::string current;
        for (const Want& w : wants) {
            if (!instance->ProgramExists(w.name) && std::strcmp(w.name, "final") != 0) {

                const auto src = instance->Program(w.name);
                if (!src || !src->found)
                    continue;
            }
            const std::string alpha = w.back || w.alpha < -1.5f ? std::string() : AlphaFor(w.name, w.alpha);
            const std::string key = KeyFor(w.name, w.back) + (alpha.empty() ? "" : "@" + alpha);
            total++;
            if (programs.contains(key)) {
                done++;
                continue;
            }
            const bool overBudget =
                std::chrono::steady_clock::now() - started > std::chrono::milliseconds(12);
            if (!pending.contains(key) && overBudget) {
                remaining++;
                if (current.empty())
                    current = w.name;
                continue;
            }
            GetProgram(w.name, w.back, nullptr, nullptr, conduit::format::unknown, alpha);
            if (programs.contains(key)) {
                done++;
            } else {
                remaining++;
                if (current.empty())
                    current = w.name;
            }
        }
        if (gpu.Api() == conduit::api::webgpu) {
            const auto vs = MakeSource(kFullscreenVertex);
            for (const auto& [name, text] : {std::pair{"builtin_reverse_depth", kReverseDepthFragment},
                                             std::pair{"builtin_copy_color", kCopyColorFragment}}) {
                ++total;
                const auto fs = MakeSource(text);
                GetProgram(name, true, &vs, &fs);
                if (programs.contains(KeyFor(name, true))) ++done;
                else { ++remaining; if (current.empty()) current = name; }
            }
        }
        {
            std::lock_guard lock(progressMutex);
            warmProgress.done = done;
            warmProgress.total = total;
            warmProgress.current = current;
        }
        return remaining;
    }

    JavaPack::WarmProgress JavaPack::Progress() const {
        std::lock_guard lock(progressMutex);
        return warmProgress;
    }

    bool JavaPack::TerrainUsable() {
        const std::string alpha = AlphaFor("gbuffers_terrain_solid", -1.0f);
        const auto it =
            programs.find(KeyFor("gbuffers_terrain_solid", false) + (alpha.empty() ? "" : "@" + alpha));
        return it != programs.end() && it->second->valid &&
               (gpu.Api() != conduit::api::webgpu || lastError.empty());
    }

    conduit::pipeline_handle JavaPack::PipelineFor(Program& p, const PipeState& st) {

        PipeKey k{};
        k.program = &p;
        uint8_t* b = k.bytes.data();
        *b++ = st.scene ? 1 : 0;
        *b++ = static_cast<uint8_t>(st.colorCount);
        *b++ = static_cast<uint8_t>(st.depth);
        *b++ = static_cast<uint8_t>((st.depthTest ? 1 : 0) | (st.depthWrite ? 2 : 0) | (st.blend ? 4 : 0) |
                                    (st.cull ? 8 : 0) | (st.firstTargetOnly ? 16 : 0) | (st.glintFallback ? 32 : 0));
        *b++ = static_cast<uint8_t>(st.depthOp);
        *b++ = static_cast<uint8_t>(st.src);
        *b++ = static_cast<uint8_t>(st.dst);
        *b++ = static_cast<uint8_t>(st.srcA);
        *b++ = static_cast<uint8_t>(st.dstA);
        *b++ = static_cast<uint8_t>(st.mask);
        for (uint32_t i = 0; i < st.colorCount && i < 8; i++)
            *b++ = static_cast<uint8_t>(st.colors[i]);
        *b++ = fragmentOverride ? 1 : 0;
        conduit::pipeline_handle recent;
        if (recentPipelines.get(k, recent)) return recent;
        const auto it = pipelines.find(k);
        if (it != pipelines.end()) {
            recentPipelines.put(k, it->second);
            return it->second;
        }
        conduit::graphics_pipeline_desc gd;
        gd.vertex = p.vs;
        gd.fragment = fragmentOverride ? fragmentOverride : p.fs;
        gd.layout = pipelineLayout;
        using namespace jshader;
        if (st.scene) {
            gd.streams[0] = {kPackVertexBytes, conduit::vertex_step::vertex};
            gd.stream_count = 1;
            const conduit::vertex_attribute_desc attrs[] = {
                {static_cast<uint32_t>(kAttribPosition), 0, conduit::format::rgb32_float, kPos},
                {static_cast<uint32_t>(kAttribColor0), 0, conduit::format::rgba8_unorm, kColor},
                {static_cast<uint32_t>(kAttribTexCoord0), 0, conduit::format::rg32_float, kUv},
                {static_cast<uint32_t>(kAttribTexCoord5), 0, conduit::format::rg32_float, kLight},
                {static_cast<uint32_t>(kAttribNormal), 0, conduit::format::rgba16_float, kNormal},
                {static_cast<uint32_t>(kAttribTexCoord2), 0, conduit::format::rg32_float, kEntity},
                {static_cast<uint32_t>(kAttribTexCoord3), 0, conduit::format::rg32_float, kMid},
                {static_cast<uint32_t>(kAttribTexCoord4), 0, conduit::format::rgba16_float, kMidBlock},
                {static_cast<uint32_t>(kAttribTangent), 0, conduit::format::rgba16_float, kTangent}};
            for (const conduit::vertex_attribute_desc& a : attrs)
                gd.attributes[gd.attribute_count++] = a;
        } else {
            gd.streams[0] = {sizeof(QuadVertex), conduit::vertex_step::vertex};
            gd.stream_count = 1;
            gd.attributes[0] = {static_cast<uint32_t>(kAttribPosition), 0, conduit::format::rgb32_float, 0};
            gd.attributes[1] = {static_cast<uint32_t>(kAttribTexCoord0), 0, conduit::format::rg32_float, 12};
            gd.attribute_count = 2;
        }

        gd.raster.cull = st.cull ? conduit::cull_mode::back : conduit::cull_mode::none;
        gd.raster.front_face = conduit::front_face::counter_clockwise;
        gd.depth_stencil.depth_test = st.depthTest;
        gd.depth_stencil.depth_write = st.depthWrite;
        gd.depth_stencil.depth_compare = st.depthOp;
        if (gpu.Api() == conduit::api::webgpu) {
            uint32_t bytes = 0;
            if (st.colorCount <= conduit::max_color_targets)
                for (uint32_t i = 0; i < st.colorCount; ++i)
                    bytes += std::max(8u, static_cast<uint32_t>(conduit::get_format_info(st.colors[i]).bytes_per_block));
            if (st.colorCount > gpu.Caps().limits.max_color_targets ||
                st.colorCount > conduit::max_color_targets ||
                bytes > gpu.Caps().limits.max_color_attachment_bytes_per_sample) {
                lastError = "shader pack exceeds WebGPU color attachment budget";
                pipelines.emplace(k, conduit::pipeline_handle{});
                return {};
            }
        }
        for (uint32_t i = 0; i < st.colorCount; i++) {
            gd.color_formats[i] = st.colors[i];
            conduit::blend_target& bt = gd.blend.targets[i];
            bt.enable = st.blend;
            bt.src_color = st.src;
            bt.dst_color = st.dst;
            bt.src_alpha = st.srcA;
            bt.dst_alpha = st.dstA;
            const bool protectedGlintTarget = st.glintFallback &&
                (i >= p.attachments.size() || !PackGlintWritesAttachment(false, p.attachments[i]));
            bt.write_mask = (p.silentMask >> i) & 1u || (st.firstTargetOnly && i > 0) || protectedGlintTarget
                                ? conduit::color_mask::none : st.mask;
        }

        if (p.source && !st.glintFallback) {
            const std::string& n = p.source->sourceName.empty() ? p.source->name : p.source->sourceName;
            if (const jshader::ProgramConfig* pc = config.Find(n); pc && !pc->blendPerBuffer.empty())
                for (uint32_t i = 0; i < st.colorCount && i < p.attachments.size(); i++) {
                    const auto it = pc->blendPerBuffer.find(p.attachments[i]);
                    if (it == pc->blendPerBuffer.end() || !it->second.set)
                        continue;
                    conduit::blend_target& bt = gd.blend.targets[i];
                    bt.enable = !it->second.off;
                    if (bt.enable) {
                        bt.src_color = GlFactor(it->second.src);
                        bt.dst_color = GlFactor(it->second.dst);
                        bt.src_alpha = GlFactor(it->second.srcA);
                        bt.dst_alpha = GlFactor(it->second.dstA);
                    }
                }
        }
        gd.color_count = st.colorCount;
        gd.depth_format = st.depth;
        gd.name = "java pack";
        const conduit::pipeline_handle h = gpu.Dev().create_graphics_pipeline(gd);
        if (!h && gpu.Api() == conduit::api::webgpu) lastError = "WebGPU shader pack pipeline could not be created";
        pipelines.emplace(k, h);
        recentPipelines.put(k, h);
        return h;
    }

    void JavaPack::FillUniforms(Program& p, const jshader::PackDrawState& draw, bool perDrawOnly) {
        jshader::UniformTable::Context ctx;
        ctx.frame = &frameState;
        ctx.draw = &draw;
        float natural[96];
        for (UniformSlot& s : perDrawOnly ? p.drawSlots : p.frameSlots) {
            std::memset(natural, 0, sizeof(natural));
            int comps = 0;
            if (s.known) {
                if (!s.resolved) {
                    s.entry = table.Lookup(s.decl.name);
                    s.resolved = true;
                }
                if (s.entry)
                    comps = jshader::UniformTable::EvaluateLookup(s.entry, ctx, natural);
                else
                    table.Evaluate(s.decl.name, ctx, natural, comps);
            }
            float* dst = (perDrawOnly ? p.drawRegs : p.frameRegs).data() + s.decl.reg * 4;
            jshader::PackUniform(s.decl, natural, dst);
        }
    }

    bool JavaPack::BindUniforms(conduit::command_list& list, Program& p, const jshader::PackDrawState& drawIn) {
        if (p.frameStamp != frameStamp) {
            p.frameStamp = frameStamp;
            p.haveDraw = false;
            p.uniformReady = false;
            p.uniformReuse.clear();
            FillUniforms(p, jshader::PackDrawState(), false);
            p.drawRegs = p.frameRegs;
        }
        if (p.anyPerDraw) {
            jshader::PackDrawState draw = drawIn;
            draw.alphaTestRef = p.alphaRef;
            if (!p.haveDraw || std::memcmp(&p.lastDraw, &draw, sizeof(jshader::PackDrawState)) != 0) {
                FillUniforms(p, draw, true);
                p.lastDraw = draw;
                p.haveDraw = true;
                p.uniformReady = false;
            }
        }
        if (p.uniformReady && p.uniformFrame == gpu.FrameNumber()) {
            list.set_bind_group(0, gpu.UniformGroup(p.uniformChunk), std::span<const uint32_t>(&p.uniformOffset, 1));
            return true;
        }
        // Repeated material/entity states can recur in A/B/A order. Reuse exact
        // uniform bytes from this GPU frame, never a previous ring lifetime.
        const auto gpuFrame = gpu.FrameNumber();
        Program::UniformLocation cached{};
        if (p.anyPerDraw && p.uniformReuse.get(gpuFrame, p.drawRegs, cached)) {
            p.uniformFrame = gpuFrame;
            p.uniformChunk = cached.chunk;
            p.uniformOffset = cached.offset;
            p.uniformReady = true;
            list.set_bind_group(0, gpu.UniformGroup(cached.chunk), std::span<const uint32_t>(&p.uniformOffset, 1));
            return true;
        }
        const uint64_t bytes = static_cast<uint64_t>(std::max(1, p.regs)) * 16;
        const RingSlice slice =
            gpu.Ring(bytes, std::max<uint32_t>(256, gpu.Caps().limits.uniform_buffer_alignment));
        if (!slice.data)
            return false;
        std::memcpy(slice.data, p.drawRegs.data(), static_cast<size_t>(bytes));
        const uint32_t offset = static_cast<uint32_t>(slice.offset);
        p.uniformFrame = gpu.FrameNumber();
        p.uniformChunk = slice.chunk;
        p.uniformOffset = offset;
        p.uniformReady = true;
        if (p.anyPerDraw) p.uniformReuse.put(gpuFrame, p.drawRegs, {slice.chunk, offset});
        list.set_bind_group(0, gpu.UniformGroup(slice.chunk), std::span<const uint32_t>(&offset, 1));
        return true;
    }

    conduit::bind_group_handle JavaPack::GroupFor(const PackSet& set) {
        conduit::bind_group_handle hot{};
        if (recentGroups.get(set, hot)) return hot;
        const auto it = groups.find(set);
        if (it != groups.end()) {
            recentGroups.put(set, it->second);
            return it->second;
        }
        std::array<conduit::bind_group_entry, kTextureSlots * 2> entries{};
        for (uint32_t s = 0; s < kTextureSlots; s++) {
            auto& t = entries[s * 2];
            t.binding = s * 2;
            t.texture.texture = set.texture[s] ? set.texture[s] : gpu.White2D();
            t.texture.view_dim = set.texture[s] ? set.dim[s] : conduit::texture_dim::tex2d;
            auto& smp = entries[s * 2 + 1];
            smp.binding = s * 2 + 1;
            smp.sampler = SamplerFor(set.sampler[s]);
        }
        conduit::bind_group_desc gd;
        gd.layout = textureLayout;
        gd.entries = entries;
        gd.name = "java pack textures";
        const conduit::bind_group_handle g = gpu.Dev().create_bind_group(gd);
        if (g) { groups.emplace(set, g); recentGroups.put(set, g); }
        return g;
    }

    int JavaPack::ChooseSampler(const SamplerBind& s) const {
        switch (s.kind) {
        case Kind::Color:
            return config.color[static_cast<size_t>(s.index)].linear ? SLinearClamp : SPointClamp;
        case Kind::Depth:
            return SPointClamp;
        case Kind::ShadowDepth: {
            const size_t fi = s.index == 1 ? 1 : 0;
            if (s.shadow)
                return config.shadowFilterLinear[fi] ? SCompareLinear : SComparePoint;
            return config.shadowFilterLinear[fi] ? SLinearClamp : SPointClamp;
        }
        case Kind::ShadowColor:
            return config.shadowColorLinear[s.index] ? SLinearClamp : SPointClamp;
        case Kind::Noise:
            return noiseSampler;
        case Kind::Atlas:
            return textureOverride && overrideRepeat ? SPointRepeat : SAtlas;
        case Kind::Custom: {
            const auto it = customSamplers.find(s.customKey);
            return it != customSamplers.end() ? it->second : SLinearClamp;
        }
        case Kind::Image:

            return images[static_cast<size_t>(s.index)].integer ? SPointClamp : SLinearClamp;
        default:
            return SLinearClamp;
        }
    }

    std::string JavaPack::MergeHlslSamplers(const std::string& src, const std::vector<SamplerBind>& binds) const {
        return jshader::MergeHlslSamplers(src, [&](const std::string& texture, bool) -> std::string {
            for (const SamplerBind& b : binds)
                if (b.name == texture)
                    return b.kind == Kind::Atlas ? std::string("atlas") : std::to_string(ChooseSampler(b));
            return {};
        });
    }

    conduit::bind_group_handle JavaPack::Textures(conduit::command_list& list, Program& p,
                                            const std::vector<conduit::texture_handle>& attached) {
        PackSet set;
        set.texture.fill(white);
        set.sampler.fill(SLinearClamp);
        set.dim.fill(conduit::texture_dim::tex2d);
        const auto isAttached = [&](conduit::texture_handle t) {
            return std::ranges::find(attached, t) != attached.end();
        };
        for (const SamplerBind& s : p.samplers) {
            conduit::texture_handle t = white;
            const int smp = ChooseSampler(s);
            switch (s.kind) {
            case Kind::Color: {
                const Buffer& b = bufs[static_cast<size_t>(s.index)];
                t = b.used ? b.tex[b.cur] : blackTex;
                break;
            }
            case Kind::Depth:
                t = depthTexUsed[s.index] ? depth[s.index] : depth[0];
                break;
            case Kind::ShadowDepth: {
                const conduit::texture_handle depthTex =
                    s.index == 1 && shadowDepthNoTranslucents ? shadowDepthNoTranslucents : shadowDepth;
                t = depthTex ? depthTex : (gpu.Api() == conduit::api::webgpu ? depth[0] : white);
                break;
            }
            case Kind::ShadowColor:
                t = shadowColor[s.index] ? shadowColor[s.index] : white;
                break;
            case Kind::Noise:
                t = noise;
                break;
            case Kind::Atlas:
                if (textureOverride)
                    t = textureOverride;
                else if (atlas)
                    t = atlas;
                break;
            case Kind::Lightmap:
                if (lightmapTex)
                    t = lightmapTex;
                break;
            case Kind::Normals:
                t = flatNormal;
                break;
            case Kind::Specular:
            case Kind::Overlay:
                t = blackTex;
                break;
            case Kind::Custom: {
                t = customTextures[s.customKey];
                const auto dim = customDims.find(s.customKey);
                set.dim[static_cast<size_t>(s.slot)] =
                    dim != customDims.end() ? dim->second : conduit::texture_dim::tex2d;
                break;
            }
            case Kind::Image: {
                const Image& img = images[static_cast<size_t>(s.index)];
                t = img.tex;
                set.dim[static_cast<size_t>(s.slot)] = img.dim;
                break;
            }
            case Kind::Dummy:
                break;
            }
            if (t && isAttached(t)) {

                if (trace)
                    std::fprintf(stderr, "[jshader] %s samples %s while drawing to it\n",
                                 p.source ? p.source->name.c_str() : "?", s.name.c_str());
                t = FeedbackCopy(list, t);
            }
            if (!t) {
                t = white;
                set.dim[static_cast<size_t>(s.slot)] = conduit::texture_dim::tex2d;
            }
            set.texture[static_cast<size_t>(s.slot)] = t;
            set.sampler[static_cast<size_t>(s.slot)] = static_cast<uint8_t>(smp);
        }

        const auto stored = [&](conduit::texture_handle t) {
            for (int slot : p.imageSlots)
                if (images[static_cast<size_t>(slot)].tex == t)
                    return true;
            return false;
        };
        static thread_local std::vector<Gpu::TextureTransition> transitions;
        transitions.clear();
        bool sawWhite = false;
        for (const auto texture : set.texture) {
            if (!texture) continue;
            if (texture == white) {
                if (sawWhite) continue;
                sawWhite = true;
            }
            if (!stored(texture)) AppendPackRead(transitions, texture, conduit::state::shader_read);
        }
        for (int slot : p.imageSlots)
            if (images[static_cast<size_t>(slot)].tex)
                transitions.push_back({images[static_cast<size_t>(slot)].tex, conduit::state::shader_write});
        gpu.TransitionBatch(list, transitions);
        return GroupFor(set);
    }

    bool JavaPack::CreateStorage() {
        conduit::device& dev = gpu.Dev();
        constexpr conduit::texture_usage kImage =
            conduit::texture_usage::sampled | conduit::texture_usage::storage | conduit::texture_usage::copy_dst;
        uint64_t zero = 256;
        for (Image& img : images) {
            if (img.colorBuffer >= 0)
                continue;
            const jshader::CustomImage& info = img.info;
            img.w = info.relative
                        ? std::max(1u, static_cast<uint32_t>(static_cast<float>(width) * info.relativeWidth))
                        : static_cast<uint32_t>(info.width);
            img.h =
                info.relative
                    ? std::max(1u, static_cast<uint32_t>(static_cast<float>(height) * info.relativeHeight))
                    : static_cast<uint32_t>(info.height);
            img.d = img.dim == conduit::texture_dim::tex3d ? static_cast<uint32_t>(info.depth) : 1u;
            conduit::texture_desc td;
            td.dim = img.dim;
            td.format = img.format;
            td.width = img.w;
            td.height = img.h;
            td.depth_or_layers = img.d;
            td.usage = kImage;
            td.name = info.name.c_str();
            img.tex = dev.create_texture(td);
            if (!img.tex) {
                Log("jshader", "image {} ({}x{}x{}) could not be created", info.name.c_str(), img.w, img.h,
                    img.d);
                continue;
            }
            gpu.SetState(img.tex, conduit::state::undefined);
            owned.push_back(img.tex);
            const uint64_t pitch =
                (static_cast<uint64_t>(img.w) * conduit::get_format_info(img.format).bytes_per_block + 255) &
                ~uint64_t(255);
            zero = std::max(zero, pitch * img.h * img.d);
        }

        conduit::texture_desc dd;
        dd.format = conduit::format::rgba8_unorm;
        dd.usage = conduit::texture_usage::storage | conduit::texture_usage::sampled;
        dd.name = "pack dummy image";
        dummyStorage = dev.create_texture(dd);
        if (dummyStorage) {
            gpu.SetState(dummyStorage, conduit::state::undefined);
            owned.push_back(dummyStorage);
        }
        conduit::buffer_desc bd;
        bd.usage = conduit::buffer_usage::storage | conduit::buffer_usage::copy_dst;
        for (const jshader::BufferObject& b : config.bufferObjects) {
            bd.size =
                b.relative
                    ? std::max<uint64_t>(16, static_cast<uint64_t>(static_cast<double>(b.size) *
                                                                   (width * b.scaleX) * (height * b.scaleY)))
                    : std::max<uint64_t>(16, b.size);
            bd.name = "pack ssbo";
            ssbo[static_cast<size_t>(b.index)] = dev.create_buffer(bd);
            zero = std::max(zero, bd.size);
        }
        bd.size = 256;
        bd.name = "pack dummy ssbo";
        dummySsbo = dev.create_buffer(bd);
        conduit::buffer_desc zd;
        zd.size = zero;
        zd.usage = conduit::buffer_usage::copy_src | conduit::buffer_usage::copy_dst;
        zd.name = "pack zeroes";
        zeroBuffer = dev.create_buffer(zd);
        zeroBytes = zero;
        storageFresh = true;
        if (!dummyStorage || !dummySsbo || !zeroBuffer)
            return false;
        std::vector<conduit::bind_group_entry> entries;
        for (uint32_t i = 0; i < kSsboSlots; i++) {
            conduit::bind_group_entry e;
            e.binding = i;
            e.buffer.buffer = ssbo[i] ? ssbo[i] : dummySsbo;
            entries.push_back(e);
        }
        conduit::bind_group_desc gd;
        gd.layout = bufferLayout;
        gd.entries = entries;
        gd.name = "java pack buffers";
        bufferGroup = dev.create_bind_group(gd);
        return static_cast<bool>(bufferGroup);
    }

    void JavaPack::ClearImages(conduit::command_list& list, bool all) {
        if (!zeroBuffer)
            return;
        if (storageFresh) {
            list.barrier(conduit::buffer_barrier{zeroBuffer, conduit::state::undefined, conduit::state::copy_dst});
            list.fill_buffer(zeroBuffer, 0, zeroBytes, 0);
            list.barrier(conduit::buffer_barrier{zeroBuffer, conduit::state::copy_dst, conduit::state::copy_src});
            for (conduit::buffer_handle b : ssbo) {
                if (!b)
                    continue;
                const conduit::buffer_desc* d = gpu.Dev().get_desc(b);
                list.barrier(conduit::buffer_barrier{b, conduit::state::undefined, conduit::state::copy_dst});
                if (d)
                    list.copy_buffer(b, 0, zeroBuffer, 0, std::min(d->size, zeroBytes));
                list.barrier(conduit::buffer_barrier{b, conduit::state::copy_dst, conduit::state::shader_write});
            }
            list.barrier(conduit::buffer_barrier{dummySsbo, conduit::state::undefined, conduit::state::shader_write});
            gpu.Transition(list, dummyStorage, conduit::state::shader_write);
        }
        for (Image& img : images) {
            if (img.colorBuffer >= 0 || !img.tex || !(all || storageFresh || img.info.clear))
                continue;
            gpu.Transition(list, img.tex, conduit::state::copy_dst);
            conduit::buffer_texture_copy c;
            c.buffer_row_pitch = static_cast<uint32_t>(
                (static_cast<uint64_t>(img.w) * conduit::get_format_info(img.format).bytes_per_block + 255) &
                ~uint64_t(255));
            c.width = img.w;
            c.height = img.h;
            c.depth = img.d;
            list.copy_buffer_to_texture(img.tex, zeroBuffer, std::span<const conduit::buffer_texture_copy>(&c, 1));
            gpu.Transition(list, img.tex, conduit::state::shader_read);
        }
        storageFresh = false;
    }

    conduit::bind_group_handle JavaPack::ImageGroup(uint32_t mask) {
        const auto it = imageGroups.find(mask);
        if (it != imageGroups.end())
            return it->second;
        std::vector<conduit::bind_group_entry> entries;
        for (uint32_t i = 0; i < kImageSlots; i++) {
            conduit::bind_group_entry e;
            e.binding = i;
            const bool used = (mask >> i) & 1u && i < images.size() && images[i].tex;
            e.texture.texture = used ? images[i].tex : dummyStorage;
            e.texture.view_dim = used ? images[i].dim : conduit::texture_dim::tex2d;
            entries.push_back(e);
        }
        conduit::bind_group_desc gd;
        gd.layout = imageLayout;
        gd.entries = entries;
        gd.name = "java pack images";
        const conduit::bind_group_handle g = gpu.Dev().create_bind_group(gd);
        imageGroups.emplace(mask, g);
        return g;
    }

    void JavaPack::BindStorage(conduit::command_list& list, const Program& p) {
        if (gpu.Api() == conduit::api::webgpu) return;
        const conduit::bind_group_handle g = ImageGroup(p.imageMask);
        if (g)
            list.set_bind_group(2, g);
        if (bufferGroup)
            list.set_bind_group(3, bufferGroup);
    }

    void JavaPack::StorageBarrier(conduit::command_list& list, const Program& p) {
        for (int slot : p.imageSlots)
            if (images[static_cast<size_t>(slot)].tex)
                list.uav_barrier(images[static_cast<size_t>(slot)].tex);
        if (!config.bufferObjects.empty())
            for (conduit::buffer_handle b : ssbo)
                if (b)
                    list.uav_barrier(b);
    }

    JavaPack::Program* JavaPack::GetCompute(const std::string& progName, size_t index) {
        if (gpu.Api() == conduit::api::webgpu) return nullptr;
        static const char* const skip = std::getenv("JSHADER_SKIP");
        if (skip && (" " + std::string(skip) + " ").contains(" " + progName + ":" + std::to_string(index) + " "))
            return nullptr;
        const std::string key = "cs:" + progName + ":" + std::to_string(index);
        const auto ready = programs.find(key);
        if (ready != programs.end())
            return ready->second->valid ? ready->second.get() : nullptr;
        auto it = pending.find(key);
        if (it == pending.end()) {
            const std::shared_ptr<jshader::ProgramSource> source = instance->Program(progName);
            if (!source || index >= source->compute.size()) {
                programs[key] = std::make_unique<Program>();
                return nullptr;
            }
            jshader::TransformOptions opts;
            opts.macros = instance->EngineMacros();
            opts.preprocess = jshader::PreprocessGlsl;
            opts.zeroToOneDepth = true;
            opts.splitSamplers = true;
            opts.explicitLod = true;
            PlaceholdersForUndeclaredImages(source->compute[index].text);
            for (const auto& [imgName, slot] : imageSlotOf) {
                opts.imageSlots[imgName] = slot;
                opts.imageFormats[imgName] =
                    jshader::ImageFormatQualifier(images[static_cast<size_t>(slot)].info.internalFormat);
            }
            const conduit::api api = gpu.Api();
            const jshader::RhiShaderKind kind = (api == conduit::api::vulkan || api == conduit::api::gles) ? jshader::RhiShaderKind::SpirV
                                                : api == conduit::api::d3d12 ? jshader::RhiShaderKind::Dxbc
                                                : api == conduit::api::webgpu ? jshader::RhiShaderKind::Wgsl
                                                : api == conduit::api::metal ? jshader::RhiShaderKind::Msl
                                                                         : jshader::RhiShaderKind::Hlsl;
            const jshader::DxbcCompiler dxbc = jshader::SystemDxbcCompiler();
            auto computeText = source->compute[index];
            if (shadowResPatch > 0)
                PatchShadowResolution(computeText.text, shadowResPatch);
            auto fut = pool.Submit([text = std::move(computeText), opts, kind, dxbc]() {
                auto c = std::make_shared<Converted>();
                c->isCompute = true;
                c->computeTransform = jshader::TransformCompute(text, opts);
                if (!c->computeTransform.ok()) {
                    c->error = c->computeTransform.stage.error;
                    return c;
                }
                c->computeProgram = jshader::BuildRhiCompute(c->computeTransform, kind, dxbc);
                c->ok = c->computeProgram.ok;
                if (!c->ok)
                    c->error = c->computeProgram.error;
                return c;
            });
            it = pending.emplace(key, fut).first;
        }
        if (it->second.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            return nullptr;
        const std::shared_ptr<Converted> c = it->second.get();
        pending.erase(it);
        if (!c->ok) {
            Log("jshader", "compute {} #{} failed: {}", progName, index, c->error.substr(0, 1500));
            if (lastError.empty())
                lastError = progName + ".csh: " + c->error.substr(0, 300);
            programs[key] = std::make_unique<Program>();
            return nullptr;
        }
        if (const char* dump = std::getenv("JSHADER_DUMP"))
            if (progName == dump)
                std::fprintf(stderr, "---- %s compute\n%s\n", progName.c_str(), c->computeTransform.stage.glsl.c_str());
        return FinishCompute(key, progName, *c);
    }

    JavaPack::Program* JavaPack::FinishCompute(const std::string& key, const std::string& progName,
                                               const Converted& c) {
        auto p = std::make_unique<Program>();
        p->compute = true;
        p->dispatch = c.computeTransform;
        const jshader::RhiCompute& rc = c.computeProgram;
        conduit::shader_desc sd;
        sd.format = rc.kind == jshader::RhiShaderKind::Wgsl ? conduit::shader_format::wgsl
                    : rc.kind == jshader::RhiShaderKind::SpirV  ? conduit::shader_format::spirv
                    : rc.kind == jshader::RhiShaderKind::Dxbc ? conduit::shader_format::dxbc
                    : rc.kind == jshader::RhiShaderKind::Msl  ? conduit::shader_format::msl
                                                              : conduit::shader_format::hlsl;
        sd.name = progName.c_str();
        if (sd.format == conduit::shader_format::msl)
            sd.entry = "main0";
        sd.stage = conduit::shader_stage::compute;
        std::vector<uint8_t> csCode = rc.code;
        if (sd.format == conduit::shader_format::hlsl && gpu.Api() == conduit::api::d3d11) {
            const std::string merged =
                MergeHlslSamplers(std::string(rc.code.begin(), rc.code.end()), ResolveAll(progName, rc.samplers));
            csCode.assign(merged.begin(), merged.end());
        }
        sd.code = csCode;
        p->cs = gpu.Dev().create_shader(sd);
        p->valid = static_cast<bool>(p->cs);
        for (const std::string& img : rc.images)
            if (!imageSlotOf.contains(img))
                for (const jshader::SamplerDecl& s : c.computeTransform.stage.samplers)
                    if (s.image && s.name == img)
                        EnsurePlaceholderImage(img, s.type, s.imageFormat);
        FillProgramResources(*p, progName, rc.samplers, rc.images, c.computeTransform.stage.uniforms,
                             rc.uniformRegs);
        if (p->valid) {
            conduit::compute_pipeline_desc cd;
            cd.compute = p->cs;
            cd.layout = pipelineLayout;
            cd.name = progName.c_str();
            p->computePipeline = gpu.Dev().create_compute_pipeline(cd);
            p->valid = static_cast<bool>(p->computePipeline);
        }
        Program* raw = p.get();
        programs[key] = std::move(p);
        return raw;
    }

    bool JavaPack::RunCompute(conduit::command_list& list, const std::string& progName, uint32_t renderW,
                              uint32_t renderH) {
        const std::shared_ptr<jshader::ProgramSource> source = instance->Program(progName);
        if (!source)
            return true;
        bool allReady = true;
        for (size_t i = 0; i < source->compute.size(); i++) {
            const std::string key = "cs:" + progName + ":" + std::to_string(i);
            Program* p = GetCompute(progName, i);
            if (!p) {

                if (pending.contains(key))
                    allReady = false;
                continue;
            }
            const conduit::bind_group_handle textures = Textures(list, *p, {});
            if (!textures)
                continue;
            list.set_pipeline(p->computePipeline);
            jshader::PackDrawState d;
            d.viewHeight = static_cast<int>(renderH);
            if (!BindUniforms(list, *p, d))
                continue;
            list.set_bind_group(1, textures);
            BindStorage(list, *p);
            const jshader::ComputeResult& cr = p->dispatch;
            uint32_t groups[3] = {1, 1, 1};
            if (cr.fixedGroups) {
                for (int a = 0; a < 3; a++)
                    groups[a] = cr.workGroups[a];
            } else {
                const float sx = static_cast<float>(renderW) * cr.workGroupsRender[0];
                const float sy = static_cast<float>(renderH) * cr.workGroupsRender[1];
                groups[0] = std::max(1u, (static_cast<uint32_t>(std::ceil(sx)) + cr.localSize[0] - 1) /
                                             cr.localSize[0]);
                groups[1] = std::max(1u, (static_cast<uint32_t>(std::ceil(sy)) + cr.localSize[1] - 1) /
                                             cr.localSize[1]);
            }
            const uint32_t limit = 65535;
            if (groups[0] && groups[1] && groups[2] && groups[0] <= limit && groups[1] <= limit &&
                groups[2] <= limit)
                list.dispatch(groups[0], groups[1], groups[2]);
            StorageBarrier(list, *p);
            if (trace)
                std::fprintf(stderr, "[jshader] compute %s #%zu groups %ux%ux%u\n", progName.c_str(), i,
                             groups[0], groups[1], groups[2]);
        }
        return allReady;
    }

}
