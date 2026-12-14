#include "client/systems/javashaders/Transform.hpp"

#if PERLIN_TESS_TEST_NATIVE
#include "client/systems/javashaders/GlslangBridge.hpp"
#include "client/systems/javashaders/RhiBackend.hpp"
#endif

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>

using namespace perlin::jshader;

namespace {
    ExpandedSource Source(const char* code) {
        ExpandedSource s;
        s.text = code;
        return s;
    }
    std::string Preprocess(const std::string& text, Stage, std::string&) {
        return text;
    }
    int failures = 0;
    void Check(bool condition, const char* what) {
        if (!condition) {
            std::fprintf(stderr, "FAIL: %s\n", what);
            ++failures;
        }
    }
}

int main(int argc, char** argv) {
    TransformOptions opts;
    opts.preprocess = Preprocess;
    opts.splitSamplers = true;
    opts.flipVertexY = true;
    opts.zeroToOneDepth = true;
    if (argc == 5) {
        opts.splitSamplers = std::getenv("PERLIN_TEST_COMBINED_SAMPLERS") == nullptr;
        ExpandedSource sources[4];
        for (int i = 0; i < 4; ++i) {
            std::ifstream f(argv[i + 1]);
            sources[i].text.assign(std::istreambuf_iterator<char>(f), {});
            if (sources[i].text.empty())
                return 2;
        }
        auto result = TransformProgram(sources[0], sources[3], opts, &sources[1], &sources[2]);
        if (!result.ok()) {
            std::fprintf(stderr, "%s\n", result.Error().c_str());
            return 1;
        }
        for (int i = 0; i < 4; ++i)
            std::ofstream(std::string(argv[i + 1]) + ".translated") << result.Stages()[i]->glsl;
        return 0;
    }
    const auto vs = Source(R"(
#version 450 compatibility
out vec2 uv;
flat out mat3 basis;
flat out uint material;
uniform mat4 gbufferModelView;
void main() { gl_Position = gl_Vertex; uv = gl_MultiTexCoord0.xy; basis = mat3(gbufferModelView); material = 7u; }
)");
    auto tc = Source(R"(
#version 450
layout(vertices = 3) out;
in vec2 uv[];
flat in mat3 basis[];
flat in uint material[];
out vec2 tc_uv[];
flat out mat3 tc_basis[];
flat out uint tc_material[];
patch out float amplitude;
uniform float strength;
void main() {
    gl_out[gl_InvocationID].gl_Position = gl_in[gl_InvocationID].gl_Position;
    tc_uv[gl_InvocationID] = uv[gl_InvocationID];
    tc_basis[gl_InvocationID] = basis[gl_InvocationID];
    tc_material[gl_InvocationID] = material[gl_InvocationID];
    if (gl_InvocationID == 0) {
        amplitude = strength;
        gl_TessLevelOuter[0] = 2.0; gl_TessLevelOuter[1] = 2.0; gl_TessLevelOuter[2] = 2.0;
        gl_TessLevelInner[0] = 2.0;
    }
}
)");
    auto te = Source(R"(
#version 450
layout(triangles, equal_spacing, ccw) in;
in vec2 tc_uv[];
flat in mat3 tc_basis[];
flat in uint tc_material[];
patch in float amplitude;
out vec2 texcoord;
flat out mat3 normalMatrix;
flat out uint surface;
uniform sampler2D displacement;
uniform float strength;
void main() {
    texcoord = tc_uv[0] * gl_TessCoord.x + tc_uv[1] * gl_TessCoord.y + tc_uv[2] * gl_TessCoord.z;
    normalMatrix = tc_basis[0]; surface = tc_material[0];
    gl_Position = gl_in[0].gl_Position * gl_TessCoord.x + gl_in[1].gl_Position * gl_TessCoord.y + gl_in[2].gl_Position * gl_TessCoord.z;
    gl_Position.y += amplitude * strength * textureLod(displacement, texcoord, 0.0).r;
}
)");
    const auto fs = Source(R"(
#version 450
in vec2 texcoord;
flat in mat3 normalMatrix;
flat in uint surface;
uniform sampler2D albedo;
layout(location = 0) out vec4 color;
void main() { color = texture(albedo, texcoord) * vec4(normalMatrix[0], float(surface)); }
)");
    auto p = TransformProgram(vs, fs, opts, &tc, &te);
    Check(p.ok(), p.Error().c_str());
    Check(p.tessellated && p.patchControlPoints == 3 && p.Stages().size() == 4, "four linked stages");
    if (p.ok()) {
        Check(p.vertex.glsl.contains("flat out mat3 basis;"), "native matrix output");
        Check(p.tessControl.glsl.contains("flat in mat3 basis[];"), "per-vertex matrix array");
        Check(p.tessControl.glsl.contains("patch out float amplitude;"), "patch output");
        Check(p.tessEvaluation.glsl.contains("patch in float amplitude;"), "patch input");
        Check(p.tessControl.glsl.find("layout(vertices = 3) out;") < p.tessControl.glsl.find("out vec2 tc_uv"), "layout before output arrays");
        Check(!p.vertex.glsl.contains("gl_Position.y = -gl_Position.y"), "vertex remains in source clip space");
        Check(p.tessEvaluation.glsl.contains("gl_Position.y = -gl_Position.y"), "evaluation flips Y exactly once");
        Check(p.tessEvaluation.glsl.contains("gl_Position.z = (gl_Position.z + gl_Position.w) * 0.5"), "evaluation remaps depth");
        Check(p.uniformRegs == 5, "uniform declared in two tess stages shares one register");
        Check(p.tessEvaluation.samplers.size() == 1 && p.fragment.samplers.size() == 1 &&
              p.tessEvaluation.samplers[0].binding != p.fragment.samplers[0].binding, "samplers use shared binding space");
        for (const StageResult* stage : p.Stages()) {
            Check(stage->uniforms.size() == p.uniforms.size(), "shared uniform layout");
            Check(!stage->glsl.contains("/*VARYING_IN*/") && !stage->glsl.contains("/*VARYING_OUT*/"), "no unresolved markers");
        }
    }
#if PERLIN_TESS_TEST_NATIVE
    auto nativeOpts = opts;
    nativeOpts.preprocess = PreprocessGlsl;
    const auto native = TransformProgram(vs, fs, nativeOpts, &tc, &te);
    Check(native.ok(), native.Error().c_str());
    if (native.ok()) {
        auto compiled = BuildRhiProgram(native, RhiShaderKind::SpirV, {});
        Check(compiled.ok, compiled.error.c_str());
        Check(!compiled.vertex.empty() && !compiled.tessControl.empty() &&
              !compiled.tessEvaluation.empty() && !compiled.fragment.empty(), "all SPIR-V stages compiled");
        const auto hlsl = BuildRhiProgram(native, RhiShaderKind::Hlsl, {});
        Check(hlsl.ok, hlsl.error.c_str());
        if (hlsl.ok) {
            const std::string hull(hlsl.tessControl.begin(), hlsl.tessControl.end());
            const std::string domain(hlsl.tessEvaluation.begin(), hlsl.tessEvaluation.end());
            Check(hull.contains("[domain(\"tri\")]") && hull.contains("[outputcontrolpoints(3)]") &&
                  hull.contains("[patchconstantfunc("), "native HLSL hull entry point");
            Check(domain.contains("[domain(\"tri\")]") && domain.contains("OutputPatch<"),
                  "native HLSL domain entry point");
        }
#ifdef _WIN32
        const auto dxbc = BuildRhiProgram(native, RhiShaderKind::Dxbc, SystemDxbcCompiler());
        Check(dxbc.ok, dxbc.error.c_str());
        Check(!dxbc.tessControl.empty() && !dxbc.tessEvaluation.empty(), "native DXBC hull/domain bytecode");
#ifdef PERLIN_TEST_RUNTIME_DXC
        const auto dxil = BuildRhiProgram(native, RhiShaderKind::Dxbc, SystemDxbcCompiler(true));
        Check(dxil.ok, dxil.error.c_str());
        Check(!dxil.tessControl.empty() && !dxil.tessEvaluation.empty(), "native DXIL hull/domain bytecode");
#endif
#endif
    }
#endif
    Check(!TransformProgram(vs, fs, opts, &tc, nullptr).ok(), "missing evaluation stage rejected");
    auto broken = te;
    broken.text.replace(broken.text.find("tc_uv[]"), 7, "missing[]");
    Check(!TransformProgram(vs, fs, opts, &tc, &broken).ok(), "unmatched input rejected");
    broken = te;
    broken.text.replace(broken.text.find("triangles"), 9, "quads");
    Check(!TransformProgram(vs, fs, opts, &tc, &broken).ok(), "quad domain rejected on triangle mesh");
    broken = tc;
    broken.text.replace(broken.text.find("vertices = 3"), 12, "vertices = 4");
    Check(!TransformProgram(vs, fs, opts, &broken, &te).ok(), "non-three control output rejected");
    // Fixed-size patch arrays occupy multiple locations, unlike the outer
    // per-control-point array. A following varying must not overlap them.
    auto patchControl = tc;
    auto patchEvaluation = te;
    const auto replaceOnce = [](std::string& text, const std::string& from, const std::string& to) {
        text.replace(text.find(from), from.size(), to);
    };
    replaceOnce(patchControl.text, "patch out float amplitude;",
                "patch out float amplitude[3]; patch out vec2 extra;");
    replaceOnce(patchControl.text, "amplitude = strength;",
                "amplitude[0] = strength; amplitude[1] = 2.0; amplitude[2] = 3.0; extra = vec2(1.0);");
    replaceOnce(patchEvaluation.text, "patch in float amplitude;",
                "patch in float amplitude[3]; patch in vec2 extra;");
    replaceOnce(patchEvaluation.text, "amplitude * strength", "(amplitude[0] + extra.x) * strength");
    const auto arrays = TransformProgram(vs, fs, opts, &patchControl, &patchEvaluation);
    Check(arrays.ok(), arrays.Error().c_str());
    if (arrays.ok()) {
        Check(arrays.tessControl.glsl.contains("patch out float amplitude[3];"), "patch array retained");
        Check(arrays.tessEvaluation.glsl.contains("patch in float amplitude[3];"), "patch array linked");
    }
    auto wrongArray = patchEvaluation;
    replaceOnce(wrongArray.text, "amplitude[3]", "amplitude[2]");
    Check(!TransformProgram(vs, fs, opts, &patchControl, &wrongArray).ok(), "patch array length mismatch rejected");
    auto locatedVs = vs;
    auto locatedTc = tc;
    replaceOnce(locatedVs.text, "out vec2 uv;", "layout(location = 8) out vec2 uv;");
    replaceOnce(locatedTc.text, "in vec2 uv[];", "layout(location = 8) in vec2 otherUV[];");
    replaceOnce(locatedTc.text, "= uv[", "= otherUV[");
    Check(TransformProgram(locatedVs, fs, opts, &locatedTc, &te).ok(), "explicit locations link renamed inputs");
    auto duplicate = locatedTc;
    replaceOnce(duplicate.text, "in vec2 otherUV[];",
                "in vec2 otherUV[]; layout(location = 8) in vec2 repeated[];");
    Check(!TransformProgram(locatedVs, fs, opts, &duplicate, &te).ok(), "duplicate input location rejected");
    auto failed = vs;
    failed.ok = false;
    failed.error = "missing vertex include";
    Check(TransformProgram(failed, fs, opts, &tc, &te).Error().contains(failed.error), "vertex include error retained");
    failed = tc;
    failed.ok = false;
    failed.error = "missing control include";
    Check(TransformProgram(vs, fs, opts, &failed, &te).Error().contains(failed.error), "control include error retained");
    Check(!TransformProgram({}, fs, opts, &tc, &te).ok(), "missing explicit vertex stage rejected");
    ProgramSource emptyStage;
    emptyStage.hasTessControlFile = true;
    Check(emptyStage.HasTessellation(), "empty declared control stage remains a tessellation program");
#if PERLIN_TESS_TEST_NATIVE
    if (arrays.ok()) {
        auto nativeOpts = opts;
        nativeOpts.preprocess = PreprocessGlsl;
        const auto nativeArrays = TransformProgram(vs, fs, nativeOpts, &patchControl, &patchEvaluation);
        Check(nativeArrays.ok(), nativeArrays.Error().c_str());
        if (nativeArrays.ok()) {
            const auto compiled = BuildRhiProgram(nativeArrays, RhiShaderKind::SpirV, {});
            Check(compiled.ok, compiled.error.c_str());
        }
    }
#endif
    const auto basic = TransformProgram(Source("#version 120\nvarying vec2 uv; void main() { gl_Position = gl_Vertex; uv = gl_MultiTexCoord0.xy; }"),
        Source("#version 120\nvarying vec2 uv; void main() { gl_FragColor = vec4(uv,0,1); }"), opts);
    Check(basic.ok() && !basic.tessellated && basic.vertex.glsl.contains("gl_Position.y = -gl_Position.y"), "ordinary pipeline unchanged");
    if (!failures)
        std::puts("Java tessellation transform tests passed");
    return failures ? 1 : 0;
}
