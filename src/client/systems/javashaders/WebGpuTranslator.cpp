#include "client/systems/javashaders/WebGpuTranslator.hpp"

#if defined(PERLIN_HAS_TINT_TRANSLATOR)
#include "TintTranslator.hpp"
#endif

namespace perlin::jshader {
    bool WebGpuTranslatorAvailable() {
#ifdef PERLIN_HAS_TINT_TRANSLATOR
        return true;
#else
        return false;
#endif
    }
    bool SpirvToWgsl(const std::vector<uint32_t>& words, std::string& wgsl, std::string& error) {
#ifdef PERLIN_HAS_TINT_TRANSLATOR
        return TranslateWithTint(words, wgsl, error);
#else
        (void)words;
        wgsl.clear();
        error = "runtime Tint WGSL translator is not included in this build";
        return false;
#endif
    }
}

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
extern "C" EMSCRIPTEN_KEEPALIVE int perlin_web_has_tint() {
    return perlin::jshader::WebGpuTranslatorAvailable() ? 1 : 0;
}
#endif
