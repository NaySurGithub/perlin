#pragma once

#include "network/JavaTextures.hpp"

#include <string>

namespace perlin::java_session_detail {
    inline bool SaneColumn(int x, int z) {
        return x >= -1875000 && x <= 1875000 && z >= -1875000 && z <= 1875000;
    }

    inline std::string SkinCacheKey(const java::Textures& t) {
        return t.skin + "|" + t.cape + (t.slim ? "|slim" : "|classic");
    }
}
