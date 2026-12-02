#pragma once
#include "rd_resources.slang"

float dynamicLevel(vec3 rel)
{
    float best = 0.0;
    // The count is uniform across the draw: do not evaluate inactive lights.
    int count = clamp(int(floor(u_dynParams.y + 0.5)), 0, 8);
    [loop] for (int i = 0; i < count; i++)
        best = max(best, u_dynLights[i].w - length(rel - u_dynLights[i].xyz));
    return clamp(best, 0.0, 15.0);
}

float linearFog(float distance, float fogStart, float fogEnd)
{
    if (distance <= fogStart)
        return 0.0;
    if (distance >= fogEnd)
        return 1.0;
    return (distance - fogStart) / max(fogEnd - fogStart, 0.00001);
}

vec3 applyFog(vec3 color, float spherical, float cylindrical, float envStart, float envEnd, float rdStart,
              float rdEnd, vec4 fogColor)
{
    float fogValue = max(linearFog(spherical, envStart, envEnd), linearFog(cylindrical, rdStart, rdEnd));
    return mix(color, fogColor.rgb, fogValue * fogColor.a);
}

vec3 sampleLightmap(vec2 lightBytes)
{
    vec2 uv = clamp(lightBytes / 256.0 + vec2_splat(0.5 / 16.0), vec2_splat(0.5 / 16.0), vec2_splat(15.5 / 16.0));
    return texture2DLod(s_lightmap, uv, 0.0).rgb;
}

float rdFogDistances(float spherical, float cylindrical)
{
    return max(linearFog(spherical, u_fogEnv.x, u_fogEnv.y),
               linearFog(cylindrical, u_fogEnv.z, u_fogEnv.w)) * u_fogColor.a;
}
float rdFog(vec3 relative)
{
    return rdFogDistances(length(relative), max(length(relative.xz), abs(relative.y)));
}
