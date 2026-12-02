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
    {
        float lod = atlasLod(du2, dv2, pixelSize);
        // Magnification's nearest-coordinate adjustment pushes the tap away
        // from the same integer texel boundary. With nearest in-mip sampling
        // and nested POT mips the unadjusted tap is identical. Keep the
        // original calculation near sampler precision/tie boundaries, on
        // NPOT atlases, and whenever the footprint is minified.
        [branch] if (u_textureInfo.z >= 1.0 && maxSize2 <= pixel2 && pixelSize >= 1.0e-8)
        {
            vec2 texels = uv / pixelSize;
            vec2 phase = fract(texels);
            const float guard = 0.0078125;
            if (max(abs(texels.x), abs(texels.y)) <= 8192.0 &&
                all(phase > vec2_splat(guard)) && all(phase < vec2_splat(1.0 - guard)))
                return perlinAtlasLod(vec3(uv, layer), lod);
        }
        return sampleNearest(uv, layer, pixelSize, screenSize2, lod);
    }

    // sqrt(length(du)*length(dv)) / pixelSize equals the fourth root of
    // the product of squared derivatives in texels. For valid tile sizes
    // the original 1e-8 lower bound always maps to mip zero.
    float mipExact = 0.25 * log2(max((du2 / pixel2) * (dv2 / pixel2), 1.0));
    vec4 rgss;
    // PointMipRepeat is nearest within each mip and linear between mips.
    // For a POT atlas both mip grids are nested. If every rotated tap
    // lands inside the same finer-level texel, both mip samples are equal.
    // Keep a conservative subtexel guard for native sampler precision.
    float maxMip = u_textureInfo.z - 1.0;
    bool sameTexel = false;
    bool paired = false;
    vec2 pairLo = uv, pairHi = uv;
    float weight = 0.0;
    [branch] if (maxMip >= 0.0 && mipExact >= 2.0)
    {
        if (mipExact >= maxMip)
            sameTexel = true; // terminal mip is 1x1
        else if (max(abs(uv.x), abs(uv.y)) <= 1024.0)
        {
            float mipSize = exp2(maxMip - floor(mipExact));
            vec2 phase = fract(uv * mipSize);
            float stepSize = mipSize * pixelSize;
            const float precisionGuard = 0.0078125;
            float guard = 0.375 * stepSize + precisionGuard;
            bool2 inside = bool2(phase.x > guard && phase.x < 1.0 - guard,
                                 phase.y > guard && phase.y < 1.0 - guard);
            if (max(abs(uv.x), abs(uv.y)) * mipSize <= 8192.0)
            {
                sameTexel = all(inside);
                // One coordinate is entirely inside one texel. The other
                // spans at most two adjacent texels (mip >= 2). Only group
                // taps when none is close to a sampler rounding boundary.
                [branch] if (!sameTexel && any(inside))
                {
                    float axis = inside.x ? phase.y : phase.x;
                    vec4 positions = axis + vec4(-0.375, -0.125, 0.125, 0.375) * stepSize;
                    vec4 fraction = fract(positions);
                    if (all(fraction > vec4_splat(precisionGuard)) && all(fraction < vec4_splat(1.0 - precisionGuard)))
                    {
                        float low = floor(positions.x);
                        float high = floor(positions.w);
                        if (low == high)
                        {
                            // The centre also lies in this interval.
                            sameTexel = true;
                        }
                        else if (high == low + 1.0)
                        {
                            weight = (1.0 + (floor(positions.y) == low ? 1.0 : 0.0) + (floor(positions.z) == low ? 1.0 : 0.0)) * 0.25;
                            pairLo = uv + (inside.x ? vec2(-0.125, -0.375) : vec2(-0.375, 0.125)) * pixelSize;
                            pairHi = uv + (inside.x ? vec2(0.125, 0.375) : vec2(0.375, -0.125)) * pixelSize;
                            paired = true;
                        }
                    }
                }
            }
        }
    }
    [branch] if (sameTexel)
        rgss = perlinAtlasLod(vec3(uv, layer), mipExact);
    else if (paired)
        rgss = perlinAtlasPair(pairLo, pairHi, layer, mipExact, weight);
    else
        rgss = perlinAtlasRgss(uv, layer, pixelSize, mipExact);
    // Avoid computing the nearest-filter offset or the transition's square
    // root when all four rotated-grid samples are required anyway.
    [branch] if (maxSize2 >= pixel2 * 4.0)
        return rgss;
    float blendFactor = smoothstep(pixelSize, pixelSize * 2.0, sqrt(maxSize2));
    return mix(sampleNearest(uv, layer, pixelSize, screenSize2, atlasLod(du2, dv2, pixelSize)), rgss, blendFactor);
}
