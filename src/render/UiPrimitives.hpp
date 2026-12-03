#pragma once
#include <cstdint>

namespace perlin {
    struct UiVertex {
        float x, y, z;
        uint32_t abgr;
        float u, v;
    };
    static_assert(sizeof(UiVertex) == 24);

    struct ParticleInstance {
        float positions[4][3];
        uint32_t abgr;
        float uv[4]; // u0,v0,u1,v1
    };
    static_assert(sizeof(ParticleInstance) == 68);
    struct ParticleQuadInstance {
        ParticleInstance geometry;
        int8_t blockLight, skyLight;
    };

    // HudDoll: the HUD paper doll, composited right after the HUD (Gui) as part of it. Debug: the F3 debug
    // screen, drawn over the HUD and its paper doll. Doll (the inventory player preview) stays above the GUI
    // it belongs to.
    enum class UiLayer : uint8_t { World, WorldLate, Hand, Gui, Doll, Top, Export, HudDoll, Debug };

}
