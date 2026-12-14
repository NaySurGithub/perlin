#include "client/systems/javashaders/Transform.hpp"
#if PERLIN_TESS_TEST_NATIVE
#include "client/systems/javashaders/GlslangBridge.hpp"
#include "client/systems/javashaders/RhiBackend.hpp"
#include <SPIRV/GLSL.std.450.h>
#include <SPIRV/spirv.hpp11>
#endif
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
using namespace perlin::jshader;
namespace {
    ExpandedSource Source(const char* s) { ExpandedSource a; a.text = s; return a; }
    std::string Preprocess(const std::string& s, Stage, std::string&) { return s; }
#if PERLIN_TESS_TEST_NATIVE
    bool UsesNaNAwareMax(const std::vector<uint32_t>& words) {
        for (size_t i = 5; i < words.size();) {
            const uint32_t length = words[i] >> 16;
            if (!length || length > words.size() - i)
                return false;
            if (static_cast<spv::Op>(words[i] & 0xFFFF) == spv::Op::OpExtInst && length >= 6 &&
                words[i + 4] == GLSLstd450NMax)
                return true;
            i += length;
        }
        return false;
    }
#endif
}
int main(int argc, char** argv) {
    TransformOptions opts;
    opts.preprocess = Preprocess;
    opts.splitSamplers = std::getenv("PERLIN_TEST_COMBINED_SAMPLERS") == nullptr;
    opts.flipVertexY = true;
    opts.zeroToOneDepth = true;
    auto vs = Source("#version 330 compatibility\nout vec4 vColor;\nvoid main(){vColor=gl_Color;gl_Position=gl_Vertex;}\n");
    auto gs = Source(R"(#version 330 compatibility
layout(triangles) in;
layout(triangle_strip, max_vertices = 6) out;
in vec4 vColor[];
out vec4 color;
void main(){ for(int j=0;j<2;j++){for(int i=0;i<3;i++){
  color=vColor[i]; gl_Position=gl_in[i].gl_Position;
  gl_Position.x += float(j)*0.5; EmitVertex(); } EndPrimitive();}}
)");
    auto fs = Source("#version 330 compatibility\nin vec4 color;\n"
                     "void main(){ gl_FragData[0]=max(color, vec4(0.0));}\n");
    if (argc == 4) {
        ExpandedSource* stages[] = {&vs, &gs, &fs};
        for (int i = 0; i < 3; ++i) {
            std::ifstream f(argv[i+1]);
            stages[i]->text.assign(std::istreambuf_iterator<char>(f), {});
            if (stages[i]->text.empty()) return 2;
        }
    }
    const auto p = TransformProgram(vs, fs, opts, nullptr, nullptr, &gs);
    if (!p.ok()) { std::fprintf(stderr, "%s\n", p.Error().c_str()); return 1; }
    if (argc == 4) {
        for (int i = 0; i < 3; ++i) std::ofstream(std::string(argv[i+1]) + ".translated") << p.Stages()[i]->glsl;
        return 0;
    }
    if (!p.geometryEnabled || p.Stages().size() != 3 ||
        p.vertex.glsl.contains("gl_Position.y = -gl_Position.y") ||
        !p.geometry.glsl.contains("#define EmitVertex iris_emit_vertex") ||
        !p.geometry.glsl.contains("gl_Position.z = (gl_Position.z + gl_Position.w) * 0.5") ||
        !p.geometry.glsl.contains("in vec4 vColor[]") ||
        p.vertex.glsl.contains("out vec4 color;")) return 1;
    auto bad = gs;
    bad.text.replace(bad.text.find("layout(triangles)"), 17, "layout(lines)");
    if (TransformProgram(vs, fs, opts, nullptr, nullptr, &bad).ok()) return 1;
#if PERLIN_TESS_TEST_NATIVE
    auto native = BuildRhiProgram(p, RhiShaderKind::SpirV, {});
    if (!native.ok || native.geometry.empty()) { std::fprintf(stderr, "%s\n", native.error.c_str()); return 1; }
    const auto hlsl = BuildRhiProgram(p, RhiShaderKind::Hlsl, {});
    if (!hlsl.ok || hlsl.geometry.empty() || hlsl.vertex.empty() || hlsl.fragment.empty()) {
        std::fprintf(stderr, "HLSL geometry: %s\n", hlsl.error.c_str());
        return 1;
    }
    const std::string geometryHlsl(hlsl.geometry.begin(), hlsl.geometry.end());
    if (geometryHlsl.contains("gl_in[")) {
        std::fprintf(stderr, "GLSL geometry built-in escaped HLSL conversion\n");
        return 1;
    }
#ifdef _WIN32
    const auto dxbc = BuildRhiProgram(p, RhiShaderKind::Dxbc, SystemDxbcCompiler());
    if (!dxbc.ok || dxbc.geometry.empty()) {
        std::fprintf(stderr, "DXBC geometry: %s\n", dxbc.error.c_str());
        return 1;
    }
#ifdef PERLIN_TEST_RUNTIME_DXC
    const auto dxil = BuildRhiProgram(p, RhiShaderKind::Dxbc, SystemDxbcCompiler(true));
    if (!dxil.ok || dxil.geometry.empty()) {
        std::fprintf(stderr, "DXIL geometry: %s\n", dxil.error.c_str());
        return 1;
    }
#endif
#endif
    std::array<std::vector<uint32_t>, 3> linked;
    std::vector<uint32_t> standalone;
    std::string log;
    if (!CompileGeometryToSpirv(p, linked, log) || !UsesNaNAwareMax(linked[2]) ||
        !CompileToSpirv(p.fragment.glsl, Stage::Fragment, standalone, log) || !UsesNaNAwareMax(standalone)) {
        std::fprintf(stderr, "NaN-aware max missing from fragment SPIR-V: %s\n", log.c_str());
        return 1;
    }
#endif
    std::puts("geometry linkage, per-vertex arrays, emit conversion and invalid topology passed");
}
