#pragma once
#include "world_voxel_trace.slang"

vec3 softwareRayAlbedo(SoftwareRayHit hit)
{
    vec3 p = fract(hit.localPosition - hit.normal * 0.001);
    vec2 uv = abs(hit.normal.y) > 0.5 ? p.xz :
              (abs(hit.normal.x) > 0.5 ? vec2(p.z, 1.0 - p.y) : vec2(p.x, 1.0 - p.y));
    int mi = 262144 + 3 * int(hit.material);
    vec4 m0 = texelFetch(s_colortex15, int2(mi % 512, mi / 512), 0);
    vec4 m1 = texelFetch(s_colortex15, int2((mi + 1) % 512, (mi + 1) / 512), 0);
    vec4 m2 = texelFetch(s_colortex15, int2((mi + 2) % 512, (mi + 2) / 512), 0);
    bool top = hit.normal.y > 0.5;
    bool bottom = hit.normal.y < -0.5;
    vec2 pair = top ? m0.rg : (bottom ? m1.rg : m0.ba);
    float tile = floor(pair.x * 255.0 + 0.5) + 256.0 * floor(pair.y * 255.0 + 0.5);
    int flags = int(floor(m2.g * 255.0 + 0.5));
    bool tinted = (flags & (top ? 1 : (bottom ? 4 : 2))) != 0;
    vec3 tex = perlinAtlasLod(vec3(uv, tile), 0.0).rgb;
    if (tinted) tex *= vec3(m1.b, m1.a, m2.r);
    vec3 albedo = vvPow(clamp(tex, 0.0, 1.0), vec3_splat(2.2));
    return albedo;
}

vec3 rtHitDirect(SoftwareRayHit hit, vec3 L)
{
    float ndl = max(dot(hit.normal, L), 0.0);
    if (ndl <= 0.0 || L.y <= 0.0) return vec3_splat(0.0);
    SoftwareRayHit blocker;
    int v = traceSoftwareRay(u_rayGrid.xyz + hit.localPosition + hit.normal * 0.035,
                            L, rayBudget(), blocker);
    // Unknown space cannot establish visibility. Keep a limited ambient
    // approximation in the caller rather than fabricating a sun hit.
    if (v == 1) return vec3_splat(0.0);
    // Raster shadow coverage extends beyond the camera-local ray grid and
    // includes non-voxel objects; avoid black reflected faces at grid edges.
    vec3 tint;
    float shadow = rasterVisibility(u_rayGrid.xyz + hit.localPosition, hit.normal, L, tint);
    return vvMainLight() * tint * ndl * shadow;
}

vec3 softwareRayRadiance(SoftwareRayHit hit, vec3 L)
{
    vec3 albedo = softwareRayAlbedo(hit);
    vec3 ambient = vvSkyAmbient() * (0.15 + 0.28 * max(hit.normal.y, 0.0));
    return vec3_splat(hit.emission * 3.0) + albedo * (rtHitDirect(hit, L) + ambient);
}

vec3 rtCosineDirection(vec3 normal, float a, float b)
{
    vec3 tangent = normalize(cross(abs(normal.y) > 0.8 ? vec3(1.0, 0.0, 0.0) : vec3(0.0, 1.0, 0.0), normal));
    vec3 bitangent = cross(normal, tangent);
    float phi = 6.2831853 * a;
    float r = sqrt(b);
    return normalize(tangent * (r * cos(phi)) + bitangent * (r * sin(phi)) + normal * sqrt(1.0 - b));
}

vec3 softwareIndirect(vec3 relative, vec3 normal, vec3 L, vec3 baseline, float skylight, float strength)
{
    // Cosine-weighted Lambertian transport. BRDF*cos/pdf reduces to albedo;
    // multiply throughput at every hit, accumulate emitted and direct light.
    // Raster primary visibility is retained, and unknown geometry terminates
    // in a conservative approximation. No independent additive fake bounces.
    vec3 pos = relative - u_rayGrid.xyz + u_raySeed.xyz;
    pos -= floor(pos / 4096.0) * 4096.0;
    vec3 cell = floor(pos * 4.0);
    vec3 throughput = vec3_splat(1.0);
    vec3 radiance = vec3_splat(0.0);
    vec3 origin = relative + normal * 0.035;
    vec3 n = normal;
    float reach = u_packEffects.w < 0.5 ? 6.0 : (u_packEffects.w < 1.5 ? 12.0 : 24.0);
    int bounces = u_packEffects.w > 1.5 ? 2 : 1;
    VV_LOOP for (int bounce = 0; bounce < 2; ++bounce) {
        if (bounce >= bounces) break;
        float phase = float(bounce) * 0.37 + u_raySeed.w;
        float a = fract(hash12(cell.xz + cell.y * 3.17) + phase * 0.61803399);
        float b = fract(hash12(cell.zx + cell.y * 7.19 + 17.0) + phase * 0.75487767);
        vec3 direction = rtCosineDirection(n, a, b);
        SoftwareRayHit hit;
        int result = traceSoftwareRay(origin, direction, reach, hit);
        if (result != 1) {
            // A bounded clear segment is not proof of an unobstructed sky.
            vec3 environment = rtEnvironmentRadiance(direction) * skylight * skylight;
            radiance += throughput * (result == 0 ? mix(baseline, environment, 0.55) : baseline);
            break;
        }
        vec3 albedo = softwareRayAlbedo(hit);
        radiance += throughput * vec3_splat(hit.emission * 3.0);
        throughput *= albedo;
        radiance += throughput * rtHitDirect(hit, L);
        if (bounce + 1 == bounces) {
            radiance += throughput * baseline * 0.45;
            break;
        }
        n = hit.normal;
        origin = u_rayGrid.xyz + hit.localPosition + n * 0.035;
        cell = floor((hit.localPosition + u_raySeed.xyz) * 4.0);
    }
    // Bound variance without changing the direct shadow term. The user can
    // reduce indirect strength; values above one amplify only this estimate.
    return mix(baseline, min(radiance, vec3_splat(4.0)), clamp(strength, 0.0, 1.0));
}
