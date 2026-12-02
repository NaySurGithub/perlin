#pragma once
#include "rd_resources.slang"

float atlasLod(float du2, float dv2, float pixelSize)
{
    return 0.5 * log2(max(max(du2, dv2) / (pixelSize * pixelSize), 1.0));
}

vec4 sampleNearest(vec2 uv, float layer, float pixelSize, vec2 screenSize2, float lod)
{
    vec2 texelCoords = uv / pixelSize;
    vec2 texelCenter = floor(texelCoords + 0.5) - 0.5;
    vec2 texelOffset = texelCoords - texelCenter;
    texelOffset = (texelOffset - 0.5) * pixelSize / max(sqrt(screenSize2), vec2_splat(1.0e-8)) + 0.5;
    texelOffset = clamp(texelOffset, vec2_splat(0.0), vec2_splat(1.0));
    vec2 sampleUv = (texelCenter + texelOffset) * pixelSize;
    return perlinAtlasLod(vec3(sampleUv, layer), lod);
}

vec4 sampleBlock(vec2 uv, float layer)
{
    float pixelSize = u_textureInfo.x;
    vec2 du = dFdx(uv);
    vec2 dv = dFdy(uv);
    vec2 screenSize2 = du * du + dv * dv;
    float du2 = dot(du, du), dv2 = dot(dv, dv);
    float maxSize2 = max(screenSize2.x, screenSize2.y);
    float pixel2 = pixelSize * pixelSize;
    [branch] if (u_textureInfo.y < 0.5 || maxSize2 <= pixel2)
        return sampleNearest(uv, layer, pixelSize, screenSize2, atlasLod(du2, dv2, pixelSize));

    // sqrt(length(du)*length(dv)) / pixelSize equals the fourth root of
    // the product of squared derivatives in texels. For valid tile sizes
    // the original 1e-8 lower bound always maps to mip zero.
    float mipExact = 0.25 * log2(max((du2 / pixel2) * (dv2 / pixel2), 1.0));
    vec4 rgss = perlinAtlasRgss(uv, layer, pixelSize, mipExact);
    // Avoid computing the nearest-filter offset or the transition's square
    // root when all four rotated-grid samples are required anyway.
    [branch] if (maxSize2 >= pixel2 * 4.0)
        return rgss;
    float blendFactor = smoothstep(pixelSize, pixelSize * 2.0, sqrt(maxSize2));
    return mix(sampleNearest(uv, layer, pixelSize, screenSize2, atlasLod(du2, dv2, pixelSize)), rgss, blendFactor);
}
