#pragma once
#include "compat.slang"

UNIFORMS_BEGIN
    mat4 u_mvp;
    mat4 u_terrainClipFromRelative;
    vec4 u_camera;
    vec4 u_fogColor;
    vec4 u_fogEnv;
    vec4 u_fogSky;
    vec4 u_skyDepth;
    vec4 u_modulator;
    vec4 u_textureInfo;
    vec4 u_chunk;
    vec4 u_cloudOffset;
    vec4 u_cloudColor;
    vec4 u_dynParams;
    vec4 u_dynLights[8];
    vec4 u_uiParams;
    vec4 u_uiOverlay;
    vec4 u_uiGlintA;
    vec4 u_uiGlintB;
    vec4 u_rdMaterial;
    mat4 u_modelViewProj;
    mat4 u_viewProj;
    mat4 u_model[1];
UNIFORMS_END

SAMPLER2DARRAY(s_atlas, 0, 1);
SAMPLER2D(s_lightmap, 2, 3);
SAMPLER2D(s_sky, 22, 23);
SAMPLER2D(s_uiTex, 24, 25);
SAMPLER2D(s_uiGlint, 26, 27);

#define PERLIN_ATLAS_PAGE_LAYERS 2048.0
SAMPLER2DARRAY(s_atlas2, 86, 87);
SAMPLER2DARRAY(s_atlas3, 88, 89);
SAMPLER2DARRAY(s_atlas4, 90, 91);

float4 perlinAtlasLod(float3 uvl, float lod)
{

    float tile = floor(uvl.z + 0.5);
    [branch] if (tile >= 0.0 && tile < PERLIN_ATLAS_PAGE_LAYERS)
        return s_atlas.SampleLevel(s_atlas_s, float3(uvl.xy, tile), lod);
    float page = floor(tile * (1.0 / PERLIN_ATLAS_PAGE_LAYERS));
    float3 local = float3(uvl.xy, tile - page * PERLIN_ATLAS_PAGE_LAYERS);
    [branch] if (page < 0.5)
        return s_atlas.SampleLevel(s_atlas_s, local, lod);
    [branch] if (page < 1.5)
        return s_atlas2.SampleLevel(s_atlas2_s, local, lod);
    [branch] if (page < 2.5)
        return s_atlas3.SampleLevel(s_atlas3_s, local, lod);
    return s_atlas4.SampleLevel(s_atlas4_s, local, lod);
}

// Choose the atlas page once for all four rotated-grid taps. The previous
// four helper calls could each expand to a four-page texture-selection tree.
#define PERLIN_ROTATED_TAPS(tex, samp) (\
    tex.SampleLevel(samp, float3(uv + float2(0.125, 0.375) * pixelSize, local), lod) + \
    tex.SampleLevel(samp, float3(uv + float2(-0.125, -0.375) * pixelSize, local), lod) + \
    tex.SampleLevel(samp, float3(uv + float2(0.375, -0.125) * pixelSize, local), lod) + \
    tex.SampleLevel(samp, float3(uv + float2(-0.375, 0.125) * pixelSize, local), lod)) * 0.25
float4 perlinAtlasRgss(float2 uv, float layer, float pixelSize, float lod)
{
    float tile = floor(layer + 0.5);
    float local = tile;
    [branch] if (tile >= 0.0 && tile < PERLIN_ATLAS_PAGE_LAYERS) return PERLIN_ROTATED_TAPS(s_atlas, s_atlas_s);
    float page = floor(tile * (1.0 / PERLIN_ATLAS_PAGE_LAYERS));
    local = tile - page * PERLIN_ATLAS_PAGE_LAYERS;
    [branch] if (page < 0.5) return PERLIN_ROTATED_TAPS(s_atlas, s_atlas_s);
    [branch] if (page < 1.5) return PERLIN_ROTATED_TAPS(s_atlas2, s_atlas2_s);
    [branch] if (page < 2.5) return PERLIN_ROTATED_TAPS(s_atlas3, s_atlas3_s);
    return PERLIN_ROTATED_TAPS(s_atlas4, s_atlas4_s);
}
#undef PERLIN_ROTATED_TAPS
// Two actual rotated taps represent two groups of identical point samples.
// Select the atlas page once, just as for the four-tap path.
#define PERLIN_PAIRED_TAPS(tex, samp) (tex.SampleLevel(samp, float3(lo, local), lod) * weight + tex.SampleLevel(samp, float3(hi, local), lod) * (1.0 - weight))
float4 perlinAtlasPair(float2 lo, float2 hi, float layer, float lod, float weight)
{
    float tile = floor(layer + 0.5);
    float local = tile;
    [branch] if (tile >= 0.0 && tile < PERLIN_ATLAS_PAGE_LAYERS) return PERLIN_PAIRED_TAPS(s_atlas, s_atlas_s);
    float page = floor(tile * (1.0 / PERLIN_ATLAS_PAGE_LAYERS));
    local = tile - page * PERLIN_ATLAS_PAGE_LAYERS;
    [branch] if (page < 0.5) return PERLIN_PAIRED_TAPS(s_atlas, s_atlas_s);
    [branch] if (page < 1.5) return PERLIN_PAIRED_TAPS(s_atlas2, s_atlas2_s);
    [branch] if (page < 2.5) return PERLIN_PAIRED_TAPS(s_atlas3, s_atlas3_s);
    return PERLIN_PAIRED_TAPS(s_atlas4, s_atlas4_s);
}
#undef PERLIN_PAIRED_TAPS

float4 perlinAtlas(float3 uvl)
{

    float2 gx = ddx(uvl.xy);
    float2 gy = ddy(uvl.xy);
    float tile = floor(uvl.z + 0.5);
    [branch] if (tile >= 0.0 && tile < PERLIN_ATLAS_PAGE_LAYERS)
        return s_atlas.SampleGrad(s_atlas_s, float3(uvl.xy, tile), gx, gy);
    float page = floor(tile * (1.0 / PERLIN_ATLAS_PAGE_LAYERS));
    float3 local = float3(uvl.xy, tile - page * PERLIN_ATLAS_PAGE_LAYERS);
    if (page < 0.5)
        return s_atlas.SampleGrad(s_atlas_s, local, gx, gy);
    if (page < 1.5)
        return s_atlas2.SampleGrad(s_atlas2_s, local, gx, gy);
    if (page < 2.5)
        return s_atlas3.SampleGrad(s_atlas3_s, local, gx, gy);
    return s_atlas4.SampleGrad(s_atlas4_s, local, gx, gy);
}
