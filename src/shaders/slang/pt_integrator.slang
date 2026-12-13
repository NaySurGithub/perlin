#pragma once
#include "pt_environment.slang"
#include "world_voxel_trace.slang"

vec3 ptNormal(vec3 relative) {
    vec3 n = cross(dFdx(relative), dFdy(relative));
    float d = dot(n,n);
    if (d < 1.0e-16) return vec3(0.0, 1.0, 0.0);
    n *= inversesqrt(d);
    return dot(n, relative) > 0.0 ? -n : n;
}
vec2 ptSeed(vec3 p) {
    // Smooth, world-locked rotation avoids quarter-block discontinuities and
    // stays coherent between neighboring pixels when the camera moves.
    vec3 world = fract((p - u_rayGrid.xyz + u_raySeed.xyz) / 4096.0) * 6.283185307;
    return fract(vec2(dot(sin(world * vec3(197.0, 149.0, 233.0)), vec3(0.31, 0.21, 0.27)),
                      dot(cos(world * vec3(211.0, 173.0, 191.0)), vec3(0.23, 0.29, 0.19))));
}
vec3 ptCosineSample(vec3 n, vec2 randomValue) {
    vec3 t = normalize(cross(abs(n.y) > 0.9 ? vec3(1.0, 0.0, 0.0) : vec3(0.0, 1.0, 0.0), n));
    vec3 b = cross(n,t);
    float phi = randomValue.x * 6.283185307;
    float r = sqrt(randomValue.y);
    return normalize(t * (r*cos(phi)) + b * (r*sin(phi)) + n * sqrt(max(0.0, 1.0-randomValue.y)));
}
struct PtMaterial { vec3 albedo; float metallic; float emission; };
PtMaterial ptMaterial(vec3 color, float kind, float emission) {
    PtMaterial m;
    m.albedo = ptDecode(color);
    m.metallic = kind > 0.5 && kind < 1.5 ? 1.0 : 0.0;
    m.emission = emission;
    return m;
}
float ptTileFlags(float tile) {
    vec2 uv = vec2((mod(tile, 256.0) + 0.5) / 256.0, (floor(tile / 256.0) + 0.5) / 64.0);
    return floor(texture2DLod(s_tileFlags, uv, 0.0).r * 255.0 + 0.5);
}
PtMaterial ptHitMaterial(SoftwareRayHit hit) {
    vec3 p = fract(hit.localPosition - hit.normal * 0.001);
    vec2 uv = abs(hit.normal.y) > 0.5 ? p.xz :
              (abs(hit.normal.x) > 0.5 ? vec2(p.z, 1.0 - p.y) : vec2(p.x, 1.0 - p.y));
    int index = 262144 + 3 * int(hit.material);
    vec4 m0 = texelFetch(s_colortex15, int2(index % 512, index / 512), 0);
    vec4 m1 = texelFetch(s_colortex15, int2((index+1) % 512, (index+1) / 512), 0);
    vec4 m2 = texelFetch(s_colortex15, int2((index+2) % 512, (index+2) / 512), 0);
    bool top = hit.normal.y > 0.5, bottom = hit.normal.y < -0.5;
    vec2 pair = top ? m0.rg : (bottom ? m1.rg : m0.ba);
    float tile = floor(pair.x*255.0+0.5) + 256.0*floor(pair.y*255.0+0.5);
    int flags = int(floor(m2.g*255.0+0.5));
    vec3 color = perlinAtlasLod(vec3(uv,tile),0.0).rgb;
    if ((flags & (top ? 1 : (bottom ? 4 : 2))) != 0) color *= vec3(m1.b,m1.a,m2.r);
    return ptMaterial(color, floor(ptTileFlags(tile)/16.0), hit.emission);
}
float ptShadowMap(vec3 world, vec3 n, vec3 L, mat4 matrix, vec4 info, int cascade) {
    if (info.w < 0.5) return 1.0;
    float texel = info.x * info.y;
    vec3 sc = mul(matrix, vec4(world+n*(texel*1.0+0.015),1.0)).xyz;
    if (any(sc.xy <= vec2_splat(0.0)) || any(sc.xy >= vec2_splat(1.0)) || sc.z < 0.0 || sc.z > 1.0) return 1.0;
    float bias = (0.025 + texel * (1.0 - max(dot(n,L),0.0))) / max(info.z,0.001);
    float depth = cascade == 0 ? texture2DLod(s_shadow,sc.xy,0.0).r :
                  (cascade == 1 ? texture2DLod(s_shadowB,sc.xy,0.0).r : texture2DLod(s_shadowEnt,sc.xy,0.0).r);
    // Blend depth comparisons, since filtering raw depth crosses the occluder.
    float lit = step(sc.z - bias, depth);
    vec2 offset = info.x * 0.65 * vec2(1.0, -1.0);
    for (int i = 0; i < 4; ++i) {
        vec2 uv = clamp(sc.xy + offset, 0.0, 1.0);
        depth = cascade == 0 ? texture2DLod(s_shadow, uv, 0.0).r :
                (cascade == 1 ? texture2DLod(s_shadowB, uv, 0.0).r :
                                texture2DLod(s_shadowEnt, uv, 0.0).r);
        lit += step(sc.z - bias, depth);
        offset = vec2(-offset.y, offset.x);
    }
    return lit * 0.2;
}
float ptRasterVisibility(vec3 rel, vec3 n, vec3 L) {
    vec3 world = rel + u_camera.xyz;
    float v = ptShadowMap(world,n,L,u_shadowMtx,u_shadowInfo,0);
    if (u_shadowInfoB.w > 0.0)
        v = mix(v,ptShadowMap(world,n,L,u_shadowMtxB,vec4(u_shadowInfoB.xyz,1.0),1),u_shadowInfoB.w);
    if (u_shadowInfoE.w > 0.5)
        v = min(v,ptShadowMap(world,n,L,u_shadowMtxE,u_shadowInfoE,2));
    return v;
}
float ptVisibility(vec3 rel, vec3 n, vec3 L, bool rasterFallback) {
    SoftwareRayHit blocker;
    int status = traceSoftwareRay(rel+n*0.035,L,rayBudget(),blocker);
    if (status == 1) return 0.0;
    // Include distant blockers and shapes not represented by the voxel volume.
    if (rasterFallback || status < 0) return ptRasterVisibility(rel,n,L);
    return 1.0;
}
vec3 ptDirect(vec3 rel, vec3 n, PtMaterial m) {
    vec3 L = ptSunDirection();
    float cosine = max(dot(n,L),0.0);
    if (cosine <= 0.0 || L.y <= 0.0 || m.metallic > 0.5) return vec3_splat(0.0);
    float visible = ptVisibility(rel,n,L,true);
    return m.albedo * (ptSunIrradiance() * cosine * visible);
}
// Monte Carlo transport: one BSDF-sampled continuation per intersection;
// diffuse throughput is albedo because the cosine sampling PDF cancels BRDF*cos.
// Direct light uses next-event estimation at each vertex. Rays are bounded by
// the streamed volume; unavailable geometry terminates with a conservative sky term.
vec3 ptTraceRadiance(vec3 origin, vec3 direction, vec2 seed, float sky, int maxBounces, out float firstDistance, out bool firstHit) {
    vec3 throughput = vec3_splat(1.0), radiance = vec3_splat(0.0);
    firstDistance = rayBudget(); firstHit = false;
    [loop] for (int bounce = 0; bounce < 3; ++bounce) {
        if (bounce >= maxBounces) break;
        SoftwareRayHit hit;
        int status = traceSoftwareRay(origin,direction,rayBudget(),hit);
        if (status != 1) {
            radiance += throughput * ptEnvironment(direction) * sky * (status == 0 ? 1.0 : 0.55);
            break;
        }
        vec3 rel = u_rayGrid.xyz + hit.localPosition;
        if (bounce == 0) { firstHit = true; firstDistance = length(rel-origin); }
        PtMaterial m = ptHitMaterial(hit);
        radiance += throughput * (m.albedo * m.emission * 3.5 + ptDirect(rel, hit.normal, m));
        throughput *= m.albedo;
        if (max(throughput.r, max(throughput.g, throughput.b)) < 0.02) break;
        seed = fract(seed + vec2(0.754877666,0.569840296));
        direction = m.metallic > 0.5 ? reflect(direction, hit.normal) : ptCosineSample(hit.normal, seed);
        origin = rel + hit.normal * 0.035;
    }
    return radiance;
}
int ptBounces() { return u_packEffects.w < 0.5 ? 1 : (u_packEffects.w < 1.5 ? 2 : 3); }
vec3 ptSurface(vec3 rel, vec3 n, PtMaterial m, vec2 light) {
    float sky = light.y * light.y;
    vec3 base = m.albedo * ptEnvironment(n) * sky;
    vec3 direct = sky > 0.01 ? ptDirect(rel, n, m) * sky : vec3_splat(0.0);
    vec3 indirect = base;
    float strength = clamp(u_packEffects.z, 0.0, 1.0);
    if (strength > 0.0 && u_rayGrid.w > 0.5 && dot(rel, rel) < 784.0) {
        vec2 rotation = ptSeed(rel);
        int bounces = ptBounces();
        bool mirror = m.metallic > 0.5;
        int samples = mirror ? 1 : (bounces < 3 ? 2 : 4);
        vec3 incoming = vec3_splat(0.0);
        [loop] for (int i = 0; i < samples; ++i) {
            // A rotated Hammersley set covers the hemisphere even at two rays.
            vec2 seed = fract(rotation + vec2(float(i) / float(samples), float(i % 2) * 0.5 + float(i / 2) * 0.25));
            vec3 direction = mirror ? reflect(normalize(rel), n) : ptCosineSample(n, seed);
            float distance;
            bool hit;
            incoming += ptTraceRadiance(rel + n * 0.035, direction, seed, sky, bounces, distance, hit);
        }
        indirect = m.albedo * incoming / float(samples);
        // Fade to the stable environment approximation at the volume boundary.
        float edge = 1.0-smoothstep(20.0,28.0,length(rel));
        indirect = mix(base,indirect,edge * strength);
    }
    // The raster lightmap represents block emitters outside the voxel window.
    // Emissive hits above additionally contribute real colored transport.
    float block = max(light.x, u_heldLight.x/15.0 * max(0.0,1.0-length(rel)/12.0));
    vec3 local = vec3(1.0,0.56,0.23) * block*block*block * u_packSettings[1].y * 1.4;
    return direct + indirect + m.albedo*(local+vec3_splat(m.emission*4.0));
}
vec3 ptAerial(vec3 display,vec3 rel) {
    float d = length(rel);
    float a = clamp((d-u_fogEnv.x)/max(u_fogEnv.y-u_fogEnv.x,0.001),0.0,1.0)*u_fogColor.a;
    return mix(display,ptDisplay(ptEnvironment(normalize(rel+vec3(0.0,0.0001,0.0)))),a);
}
