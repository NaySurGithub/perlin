#include "client/systems/javashaders/WebGpuTranslator.hpp"
#include "util/FileIo.hpp"
#include <limits>

#if defined(__EMSCRIPTEN__) && defined(CONDUIT_HAS_WEBGPU)
#include <emscripten.h>

// Each pthread owns a translator instance. No synchronous calls to the browser
// main thread, which can be waiting for the shader worker during pack teardown.
EM_JS(int, perlin_spirv_to_wgsl, (const void* wasm, int wasmBytes, const void* code, int bytes), {
    var state = Module['perlinShaderCompiler'];
    try {
        if (!state) {
            if (!wasmBytes) throw new Error('missing WebGPU shader compiler');
            var compiled = new WebAssembly.Module(HEAPU8.slice(wasm, wasm + wasmBytes));
            state = { exports: new WebAssembly.Instance(compiled, {}).exports };
            Module['perlinShaderCompiler'] = state;
        }
        var x = state.exports;
        var ptr = x.alloc(bytes) >>> 0;
        try {
            new Uint8Array(x.memory.buffer, ptr, bytes).set(HEAPU8.subarray(code, code + bytes));
            var result = x.convert(ptr, bytes);
            if (!result) throw new Error('shader compiler returned no output');
            var out = new Uint8Array(x.memory.buffer, x.output_ptr() >>> 0, Math.abs(result));
            Module['perlinShaderCompilerOutput'] = out.slice();
            x.clear_output();
            return result;
        } finally { x.release(ptr, bytes); }
    } catch (e) {
        // A malformed shader must not take down the game or poison later compilations.
        delete Module['perlinShaderCompiler'];
        var message = new TextEncoder().encode(String(e));
        Module['perlinShaderCompilerOutput'] = message;
        return -message.length;
    }
});
EM_JS(int, perlin_shader_compiler_loaded, (), { return Module['perlinShaderCompiler'] ? 1 : 0; });
EM_JS(void, perlin_shader_compiler_copy, (void* dst, int bytes), {
    var out = Module['perlinShaderCompilerOutput'];
    if (out && out.length === bytes) HEAPU8.set(out, dst);
    delete Module['perlinShaderCompilerOutput'];
});
#endif

namespace perlin::jshader {
    constexpr const char* kTranslatorPath = "/perlin-shader-translator.wasm";
    bool WebGpuTranslatorAvailable() {
#if defined(__EMSCRIPTEN__) && defined(CONDUIT_HAS_WEBGPU)
        std::error_code ec;
        return std::filesystem::is_regular_file(kTranslatorPath, ec);
#else
        return false;
#endif
    }

    bool SpirvToWgsl(const std::vector<uint32_t>& words, std::string& wgsl, std::string& error) {
#if defined(__EMSCRIPTEN__) && defined(CONDUIT_HAS_WEBGPU)
        constexpr size_t limit = 32u * 1024u * 1024u;
        if (words.empty() || words.size() > limit / sizeof(uint32_t)) {
            error = "SPIR-V size exceeds WebGPU translator limits";
            return false;
        }
        std::vector<uint8_t> wasm;
        if (!perlin_shader_compiler_loaded() &&
            (!file::ReadBytes(kTranslatorPath, wasm) || wasm.empty() || wasm.size() > limit)) {
            error = "missing perlin-shader-translator.wasm";
            return false;
        }
        const int size = perlin_spirv_to_wgsl(wasm.data(), static_cast<int>(wasm.size()), words.data(),
                                               static_cast<int>(words.size() * sizeof(uint32_t)));
        if (size == 0 || size > static_cast<int>(limit) || size < -static_cast<int>(limit)) {
            error = "invalid WGSL translator response size";
            return false;
        }
        std::string out(static_cast<size_t>(size < 0 ? -size : size), '\0');
        perlin_shader_compiler_copy(out.data(), static_cast<int>(out.size()));
        if (size < 0) { error = std::move(out); return false; }
        wgsl = std::move(out);
        return true;
#else
        (void)words;
        (void)wgsl;
        error = "runtime WGSL translator is available in browser builds only";
        return false;
#endif
    }
}
