// Depth-only prepass for opaque built-in terrain. Its clip position comes from
// rdTerrainClip, exactly as in terrain_solid, so the colour pass can use an
// equal-depth test and shade each visible pixel once. No colour is written.
#include "compat.slang"
#include "rd_resources.slang"
#include "rd_common.slang"

struct VsIn
{
    [[vk::location(0)]] vec3 a_position : TEXCOORD0;
    [[vk::location(2)]] vec4 a_color0 : TEXCOORD2;
    [[vk::location(4)]] vec2 a_texcoord0 : TEXCOORD4;
    [[vk::location(5)]] vec4 a_texcoord1 : TEXCOORD5;
};

[shader("vertex")]
float4 vsMain(VsIn input) : SV_Position
{
    vec3 relative;
    return rdTerrainClip(input.a_position, relative);
}

[shader("fragment")]
void fsMain()
{
}
