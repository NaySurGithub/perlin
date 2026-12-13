#pragma once
#include "vv_common.slang"
#include "vv_block_sampling.slang"
#ifdef PERLIN_SOFTWARE_RT
#include "software_ray.slang"
#endif

#define VV_TERRAIN_EXPOSURE 0.45

// Shared by the vv terrain vertex shaders and vv_terrain_depth so the depth
// prepass and the equal-depth colour pass produce identical positions.
vec4 vvTerrainClip(vec3 aPosition, vec2 aTexcoord0, float foliage, out vec3 relative)
{
    precise vec3 position = aPosition;
    if (S_WAVING > 0.001 && foliage > 0.5)
        position += vvWave(aPosition, foliage, aTexcoord0);
    precise vec3 rel = position - u_camera.xyz;
    precise vec4 clip = mul(u_terrainClipFromRelative, vec4(rel, 1.0));
    relative = rel;
    return clip;
}

vec3 faceNormal(vec3 rel)
{
    vec3 n = cross(dFdx(rel), dFdy(rel));
    float l = length(n);
    return l > 1.0e-8 ? n / l : vec3(0.0, 1.0, 0.0);
}

float vanillaShade(vec3 n)
{
    float up = max(n.y, 0.0);
    float down = max(-n.y, 0.0);
    float z = abs(n.z);
    float x = abs(n.x);
    return clamp(up * 1.0 + down * 0.5 + z * 0.8 + x * 0.6, 0.4, 1.0);
}

// Golden-angle spiral from the original PCF kernel. Only its rotation
// and global radius vary per fragment; the local tap positions are fixed.
static const vec2 kShadowDisk[20] = {
    vec2(0.2562377519, 0.6590464434),
    vec2(-1.0983301866, -0.5419140164),
    vec2(1.5181218722, -0.4419343630),
    vec2(-0.9712941797, 1.5989332745),
    vec2(-0.4125805720, -2.0808116858),
    vec2(1.8902464086, 1.3881529147),
    vec2(-2.5345997701, 0.2753252720),
    vec2(1.8077840731, -2.0571623040),
    vec2(0.0602441633, 2.9148534510),
    vec2(-2.1285190419, -2.2292166086),
    vec2(3.2331277200, 0.2165297811),
    vec2(-2.6480207774, 2.1184867152),
    vec2(0.5437542926, -3.4934698037),
    vec2(2.0357044710, 3.0587427657),
    vec2(-3.6969752946, -0.9123451490),
    vec2(3.4556455930, -1.8864022729),
    vec2(-1.3142883439, 3.8435200206),
    vec2(-1.6757274247, -3.8330063394),
    vec2(3.9325494695, 1.7421408295),
    vec2(-4.1852655499, 1.4083864090)
};

float shadowDepth(vec2 uv, float which)
{
    if (which < 0.5) return texture2DLod(s_shadow, uv, 0.0).r;
    if (which < 1.5) return texture2DLod(s_shadowB, uv, 0.0).r;
    return texture2DLod(s_shadowEnt, uv, 0.0).r;
}

vec2 rotateShadowTap(vec2 p, vec2 rotation)
{
    return vec2(p.x * rotation.x - p.y * rotation.y,
                p.x * rotation.y + p.y * rotation.x);
}

float shadowTap(vec3 p, vec3 sc, float ndl, vec4 info, float which, float taps, inout vec2 rotation, inout bool rotationReady)
{
    float texelWorld = info.y * info.x;
    vec2 edge = min(sc.xy, vec2(1.0, 1.0) - sc.xy);
    float inside = smoothstep(0.0, 0.06, min(edge.x, edge.y));
    float lit = 1.0;
    VV_BRANCH if (inside > 0.0)
    {
        float bias = (texelWorld * 1.8 * (1.0 - ndl) + 0.05) / info.z;
        // The single-tap path had zero radius. It never needed hash,
        // trigonometry, or the PCF loop.
        VV_BRANCH if (taps < 1.5)
            return mix(1.0, (sc.z - bias <= shadowDepth(sc.xy, which)) ? 1.0 : 0.0, inside);
        float radius = clamp(0.07 * S_SHADOW_SOFTNESS / max(texelWorld, 1.0e-4), 1.0, 5.0) * info.x;
        if (!rotationReady) {
            float spin = hash12(floor(p.xz * 16.0) + floor(p.y * 16.0) * 7.31) * 6.2831853;
            rotation = vec2(cos(spin), sin(spin));
            rotationReady = true;
        }
        float sum = 0.0;
        float start = 0.0;
        VV_BRANCH if (taps > 4.5)
        {
            float probe = 0.0;
            vec2 axis = rotation * (radius * 0.85);
            VV_LOOP for (int k = 0; k < 4; k++)
            {
                float stored = shadowDepth(sc.xy + axis, which);
                probe += (sc.z - bias <= stored) ? 1.0 : 0.0;
                axis = vec2(-axis.y, axis.x);
            }
            if (probe < 0.5 || probe > 3.5)
                return mix(1.0, probe * 0.25, inside);
            sum = probe;
            start = 4.0;
            taps += 4.0;
        }
        float scale = radius * inversesqrt(taps);
        VV_LOOP for (int i = 0; i < 20; i++)
        {
            if (float(i) >= taps - start)
                break;
            vec2 uv = sc.xy + rotateShadowTap(kShadowDisk[i], rotation) * scale;
            float stored = shadowDepth(uv, which);
            sum += (sc.z - bias <= stored) ? 1.0 : 0.0;
        }
        lit = mix(1.0, sum / taps, inside);
    }
    return lit;
}

vec3 shadowGlass(vec3 sc, float ndl, vec4 info, float second)
{
    float texelWorld = info.y * info.x;
    vec2 edge = min(sc.xy, vec2(1.0, 1.0) - sc.xy);
    float inside = smoothstep(0.0, 0.06, min(edge.x, edge.y));
    VV_BRANCH if (inside <= 0.5) return vec3_splat(1.0);
    float bias = (texelWorld * 1.8 * (1.0 - ndl) + 0.05) / info.z;
    vec4 glass = second > 0.5 ? texture2DLod(s_shadowTintB, sc.xy, 0.0) : texture2DLod(s_shadowTint, sc.xy, 0.0);
    return (sc.z - bias > glass.a) ? glass.rgb : vec3_splat(1.0);
}

float sunShadow(vec3 world, vec3 n, float ndl, out vec3 tint)
{
    float texelWorld = u_shadowInfo.y * u_shadowInfo.x;
    vec3 receiver = world;
    // Lock the receiver to the centres of world-space texels on axis-aligned
    // surfaces. Never snap the coordinate normal to the surface.
    VV_BRANCH if (u_packEffects.x > 0.5 && max(abs(n.x), max(abs(n.y), abs(n.z))) > 0.999) {
        vec3 snapped = (floor(world * 16.0) + vec3_splat(0.5)) * (1.0 / 16.0);
        receiver += (snapped - world) * (vec3_splat(1.0) - abs(n));
    }
    vec3 p = receiver + n * (texelWorld * 1.5 + 0.02);
    vec3 sc = mul(u_shadowMtx, vec4(p, 1.0)).xyz;
    float fade = u_shadowInfoB.w;
    tint = shadowGlass(sc, ndl, u_shadowInfo, 0.0);
    vec3 scB = vec3_splat(0.0);
    VV_BRANCH if (fade > 0.0)
    {
        scB = mul(u_shadowMtxB, vec4(p, 1.0)).xyz;
        tint = mix(tint, shadowGlass(scB, ndl, u_shadowInfoB, 1.0), fade);
    }
    if (u_shadowInfo.w < 0.5)
        return -1.0;
    float filterLevel = floor(S_SHADOW_FILTER + 0.5);
    float taps = filterLevel < 0.5 ? 1.0 : (filterLevel < 1.5 ? 6.0 : (filterLevel < 2.5 ? 12.0 : 20.0));
    float viewDist = length(world - u_camera.xyz);
    taps = viewDist > 96.0 ? 1.0 : (viewDist > 48.0 ? min(taps, 6.0) : taps);
    vec2 rotation = vec2(0.0, 0.0);
    bool rotationReady = false;
    float lit = shadowTap(p, sc, ndl, u_shadowInfo, 0.0, taps, rotation, rotationReady);
    VV_BRANCH if (fade > 0.0)
        lit = mix(lit, shadowTap(p, scB, ndl, u_shadowInfoB, 1.0, taps, rotation, rotationReady), fade);
    VV_BRANCH if (u_shadowInfoE.w > 0.5)
    {
        vec3 scE = mul(u_shadowMtxE, vec4(p, 1.0)).xyz;
        lit = min(lit, shadowTap(p, scE, ndl, u_shadowInfoE, 2.0, taps, rotation, rotationReady));
    }
    return lit;
}

vec3 vvVibrantTint(vec3 tint)
{
    float hi = max(tint.r, max(tint.g, tint.b));
    float lo = min(tint.r, min(tint.g, tint.b));
    float sat = clamp((hi - lo) / max(hi, 0.001) * 2.5, 0.0, 1.0);
    float l = dot(tint, vec3(0.2126, 0.7152, 0.0722));
    vec3 natural = mix(tint, vec3_splat(l), 0.16) * vec3(1.06, 1.0, 0.86);
    return mix(tint, natural, sat);
}

vec3 vvLit(vec3 texRgb, vec3 tint, vec3 n, vec3 rel, vec2 light, float backlight, float emissive, vec3 sunLight, vec3 skyLight, float material)
{
    float shade = vanillaShade(n);
    vec3 tintAo = vvVibrantTint(clamp(tint / max(shade, 0.01), 0.0, 1.5));
    vec3 albedo = vvPow(clamp(texRgb * tintAo, 0.0, 1.0), vec3_splat(2.2));
    VV_BRANCH if (u_skyParams.z <= 0.5)
    {
        vec3 lmOnly = vvPow(sampleLightmap(light * 240.0), vec3_splat(2.2));
        return vvTonemap(albedo * (lmOnly * 2.4 + vec3(0.05, 0.035, 0.04) * S_AMBIENT) * mix(shade, 1.0, 0.4) +
                         albedo * emissive * 2.5);
    }
    vec3 hdr;
    {
        vec3 viewDir = vec3_splat(0.0);
        bool viewReady = false;
        vec3 world = rel + u_camera.xyz;
        float skyl = light.y;
        vec3 L = lightDirection();
        float ndl = dot(n, L);
        float sky = smoothstep(0.30, 0.95, skyl);
        float sunUp = smoothstep(0.0, 0.08, L.y);

        float direct = 0.0;
        vec3 sunTint = vec3_splat(1.0);
        VV_BRANCH if ((ndl > 0.0 || backlight > 0.0) && sky > 0.0 && sunUp > 0.0)
        {
            vec3 glassTint;
            float s;
#ifdef PERLIN_SOFTWARE_RT
            SoftwareRayHit blocker;
            int ray = -1;
            VV_BRANCH if (u_rayGrid.w > 0.5 && ndl > 0.01 && backlight < 0.5 && dot(rel, rel) < 1024.0)
                ray = traceSoftwareRay(rel + n * 0.025, L, rayBudget(), blocker);
            if (ray == 1) {
                s = 0.0;
                glassTint = vec3_splat(1.0);
            } else
                s = sunShadow(world, n, max(ndl, 0.0), glassTint);
#else
            s = sunShadow(world, n, max(ndl, 0.0), glassTint);
#endif
            s = s < 0.0 ? 1.0 : mix(1.0, s, S_SHADOW_STRENGTH);
            s *= sky * vvCloudShadow(world);
            float scatter = 0.0;
            VV_BRANCH if (backlight != 0.0 && S_FOLIAGE != 0.0)
            {
                viewDir = normalize(rel);
                viewReady = true;
                float VoL = clamp(dot(viewDir, L), 0.0, 1.0);
                scatter = vvPow(VoL, 10.0) * backlight * S_FOLIAGE * (1.0 - vvRain());
            }
            float wrap = mix(max(ndl, 0.0), clamp(abs(ndl) * 0.6 + 0.35, 0.0, 1.0), backlight * clamp(S_FOLIAGE, 0.0, 1.0));
            direct = (wrap + scatter * 1.5) * s * sunUp;
            sunTint = glassTint;
        }
        float depthBelow = (u_camera.y + u_dynParams.z) - world.y;
        float submerged = vvUnderwater() * step(0.0, depthBelow);
        VV_BRANCH if (submerged > 0.5)
        {
            float caustic = vvCaustics(world, u_time.x) * max(n.y, 0.0);
            direct *= exp(-0.07 * max(depthBelow, 0.0)) * (0.55 + caustic * 1.9);
        }

        float skyView = 0.78 + 0.22 * n.y;
        vec3 ambient = skyLight * skyl * skyl * skyView * 1.2;
        ambient += sunLight * 0.06 * skyl * clamp(-n.y * 0.5 + 0.5, 0.0, 1.0) * smoothstep(0.0, 0.2, L.y);

        // A cool sky-facing term and warmer bounced ground light retain the
        // texture palette instead of grading all surfaces towards yellow.
        ambient += skyLight * skyl * (1.0 - sky) * 0.10 * u_packEffects.z;
#ifdef PERLIN_SOFTWARE_RT
        VV_BRANCH if (u_rayGrid.w > 0.5 && u_packEffects.w > 1.5 && u_packEffects.z > 0.0 &&
                      backlight < 0.5 && dot(rel, rel) < 256.0)
            ambient += softwareDiffuseBounce(rel, n, L) * u_packEffects.z;
#endif
        float bl = light.x;
        float held = u_heldLight.x / 15.0;
        VV_BRANCH if (held > 0.001 && bl <= held * 1.00001)
        {
            if (!viewReady) viewDir = normalize(rel);
            float reach = 3.0 + held * 11.0;
            float att = clamp(1.0 - length(rel) / reach, 0.0, 1.0);
            bl = max(bl, att * att * held * (0.35 + 0.65 * max(dot(n, -viewDir), 0.0)));
        }
        vec3 block = vec3(1.0, 0.70, 0.42) * (bl * bl * bl * 2.2 + bl * bl * 0.25) * S_BLOCK;

        vec3 minLight = vec3(0.012, 0.015, 0.022) * (1.0 - skyl * skyl) * S_NIGHT;
        hdr = albedo * ((sunLight * sunTint * direct + ambient) * VV_TERRAIN_EXPOSURE + block + minLight) + albedo * emissive * 3.0;
        // A small, material-selective specular lobe. Ordinary blocks and
        // foliage take the unchanged path; no extra atlas read is needed.
        VV_BRANCH if (material > 0.5 && S_REFLECTIONS > 0.5 && dot(rel, rel) > 0.001) {
            if (!viewReady) viewDir = normalize(rel);
            vec3 R = reflect(viewDir, n);
            float grazing = 1.0 - clamp(dot(n, -viewDir), 0.0, 1.0);
            float f2 = grazing * grazing;
            float f5 = f2 * f2 * grazing;
            bool metal = material < 1.5;
            vec3 F0 = metal ? mix(vec3_splat(0.30), albedo, 0.65) : vec3_splat(0.045);
            vec3 F = mix(F0, vec3_splat(1.0), f5);
            vec3 reflected = skyLight * skyl * skyl * (0.35 + 0.65 * max(R.y, 0.0));
#ifdef PERLIN_SOFTWARE_RT
            VV_BRANCH if (u_rayGrid.w > 0.5 && dot(rel, rel) < 576.0) {
                SoftwareRayHit surface;
                if (traceSoftwareRay(rel + n * 0.025, R, rayBudget(), surface) == 1)
                    reflected = softwareRayRadiance(surface, L);
            }
#endif
            float specular = vvPow(max(dot(R, L), 0.0), metal ? 48.0 : 96.0) * direct;
            hdr = hdr * (1.0 - F * (metal ? 0.55 : 0.25)) +
                  F * (reflected + sunLight * sunTint * specular) * (metal ? 0.65 : 0.45);
        }
    }
    return vvTonemap(hdr);
}

vec3 vvFogColor(vec4 haze)
{
    return mix(u_fogColor.rgb, haze.rgb, step(0.5, u_skyParams.z) * (1.0 - vvUnderwater()));
}

vec3 vvFog(vec3 color, vec2 fogDistance, vec4 haze, vec3 relative)
{
    color = mix(color, haze.rgb, haze.a);
    VV_BRANCH if (vvUnderwater() > 0.5)
    {
        float range = max(u_fogEnv.y, 6.0);
        vec3 trans = exp(-vec3(3.4, 1.7, 1.4) * fogDistance.x / range);
        return color * trans + haze.rgb * (vec3_splat(1.0) - trans);
    }
    float f = fogAmount(fogDistance.x, fogDistance.y);
    f = f * f * (3.0 - 2.0 * f);
    color = mix(color, vvFogColor(haze), f);
    // Two shadow-map probes approximate a low-cost atmospheric light shaft.
    // This uses the existing cascade, not additional render targets or passes.
    VV_BRANCH if (u_packEffects.y > 0.001 && S_FOG > 0.001 && u_shadowInfo.w > 0.5 &&
                  u_skyParams.z > 0.5 && fogDistance.x > 8.0 && fogDistance.x < 120.0) {
        vec3 L = lightDirection();
        float daylight = smoothstep(0.02, 0.2, L.y);
        if (daylight > 0.0) {
            float lit = 0.0;
            float weight = 0.0;
            VV_LOOP for (int k = 0; k < 2; ++k) {
                float t = k == 0 ? 0.30 : 0.65;
                vec3 sc = mul(u_shadowMtx, vec4(u_camera.xyz + relative * t, 1.0)).xyz;
                if (all(sc.xy > vec2_splat(0.0)) && all(sc.xy < vec2_splat(1.0)) && sc.z >= 0.0 && sc.z <= 1.0) {
                    lit += sc.z - 0.0005 <= shadowDepth(sc.xy, 0.0) ? 1.0 : 0.0;
                    weight += 1.0;
                }
            }
            float facing = max(dot(normalize(relative), L), 0.0);
            float amount = u_packEffects.y * daylight * (lit / max(weight, 1.0)) *
                smoothstep(8.0, 48.0, fogDistance.x) * (1.0 - smoothstep(80.0, 120.0, fogDistance.x)) *
                (0.015 + 0.09 * facing * facing * facing * facing) * (1.0 - vvRain());
            color = mix(color, vvTonemap(vvMainLight() * 1.5), clamp(amount, 0.0, 0.25));
        }
    }
    return color;
}

float isTile(float layer, float tile)
{
    return abs(layer - tile) < 0.5 ? 1.0 : 0.0;
}
