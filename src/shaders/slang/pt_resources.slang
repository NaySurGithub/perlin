#pragma once
#include "compat.slang"
// Engine-owned uniform and texture ABI. No Vibrant shader dependencies.
UNIFORMS_BEGIN
    mat4 u_mvp;
    mat4 u_terrainClipFromRelative;
    vec4 u_camera;
    vec4 u_fogColor;
    vec4 u_fogEnv;
    vec4 u_fogSky;
    vec4 u_modulator;
    vec4 u_textureInfo;
    vec4 u_chunk;
    vec4 u_sunDir;
    vec4 u_time;
    vec4 u_tiles;
    vec4 u_skyParams;
    vec4 u_heldLight;
    vec4 u_packSettings[8];
    vec4 u_packEffects;
    mat4 u_shadowMtx;
    vec4 u_shadowInfo;
    mat4 u_shadowMtxB;
    vec4 u_shadowInfoB;
    mat4 u_shadowMtxE;
    vec4 u_shadowInfoE;
    vec4 u_sceneInfo;
    mat4 u_invMvp;
    vec4 u_viewTexel;
    vec4 u_rayGrid;
    vec4 u_raySeed;
UNIFORMS_END
SAMPLER2D(s_lightmap, 2, 3);
SAMPLER2D(s_shadow, 4, 5);
SAMPLER2D(s_sceneColor, 8, 9);
SAMPLER2D(s_sceneDepth, 10, 11);
SAMPLER2D(s_tileFlags, 12, 13);
SAMPLER2D(s_shadowB, 16, 17);
SAMPLER2D(s_shadowEnt, 20, 21);
SAMPLER2D(s_colortex15, 82, 83);
#include "atlas_pages.slang"
