#pragma once

// Original bounded, world-space voxel traversal. The 64^3 RGBA8 grid uses
// integer pixel loads and an appended block material table, no screen depth, hardware RT, or storage-image support.
// Alpha: 0 = empty, 16 = verified empty brick, 32 = transmissive water, 127 = unknown,
// 160/192 = lower/upper half slab, 255 = opaque full block.
struct SoftwareRayHit {
    vec3 localPosition;
    vec3 normal;
    float material;
    float emission;
};

bool rayCellInside(int3 cell)
{
    return all(cell >= int3(0, 0, 0)) && all(cell < int3(64, 64, 64));
}

float rayBudget()
{
    return u_packEffects.w < 0.5 ? 16.0 : (u_packEffects.w < 1.5 ? 32.0 : 48.0);
}

// Returns 1 for a hit, 0 for a verified clear segment, -1 for unavailable
// geometry. Out-of-volume and unstreamed terrain are never assumed empty.
int traceSoftwareRay(vec3 relative, vec3 direction, float limit, out SoftwareRayHit hit)
{
    hit.localPosition = vec3_splat(0.0);
    hit.normal = vec3_splat(0.0);
    hit.material = 0.0;
    hit.emission = 0.0;
    if (u_rayGrid.w < 0.5 || dot(direction, direction) < 0.5)
        return -1;
    vec3 p = relative - u_rayGrid.xyz;
    if (any(p < vec3_splat(0.0)) || any(p >= vec3_splat(64.0)))
        return -1;
    int3 cell = int3(floor(p));
    int3 advance = int3(direction.x < 0.0 ? -1 : 1,
                        direction.y < 0.0 ? -1 : 1,
                        direction.z < 0.0 ? -1 : 1);
    vec3 delta = 1.0 / max(abs(direction), vec3_splat(1.0e-7));
    vec3 boundary = vec3(cell) + vec3(advance.x > 0 ? 1.0 : 0.0,
                                     advance.y > 0 ? 1.0 : 0.0,
                                     advance.z > 0 ? 1.0 : 0.0);
    vec3 nextT = abs(boundary - p) * delta;
    if (abs(direction.x) < 1.0e-7) nextT.x = 1.0e8;
    if (abs(direction.y) < 1.0e-7) nextT.y = 1.0e8;
    if (abs(direction.z) < 1.0e-7) nextT.z = 1.0e8;
    float t = 0.0;
    vec3 normal = -direction;
    int3 clearBrick = int3(-1, -1, -1);
    VV_LOOP for (int i = 0; i < 96; ++i) {
        if (!rayCellInside(cell)) return -1;
        // At an edge/corner, skip cells touched only at zero-length segments.
        float endT = min(nextT.x, min(nextT.y, nextT.z));
        if (endT > t && t < limit) {
            int3 brick = cell / 4;
            // Only a completely known-empty brick may suppress lookups.
            // Keep the same fine DDA arithmetic at brick boundaries, including
            // grazing ties, instead of advancing by an arbitrary epsilon.
            if (any(brick != clearBrick)) {
                int index = cell.x + 64 * (cell.z + 64 * cell.y);
                vec4 encoded = texelFetch(s_colortex15, int2(index % 512, index / 512), 0);
                int kind = int(floor(encoded.a * 255.0 + 0.5));
                if (kind == 16) clearBrick = brick;
                if (kind == 127) return -1;
                if (kind == 255 || kind == 160 || kind == 192) {
                    float enter = t;
                    float leave = min(endT, limit);
                    vec3 face = normal;
                    if (kind != 255) {
                        float lo = float(cell.y) + (kind == 192 ? 0.5 : 0.0);
                        float hi = lo + 0.5;
                        if (abs(direction.y) < 1.0e-7) {
                            if (p.y < lo || p.y >= hi) leave = enter;
                        } else {
                            float a = (lo - p.y) / direction.y;
                            float b = (hi - p.y) / direction.y;
                            float slabEnter = min(a,b);
                            if (slabEnter > enter) {
                                enter = slabEnter;
                                face = vec3(0.0, direction.y > 0.0 ? -1.0 : 1.0, 0.0);
                            }
                            leave = min(leave, max(a,b));
                        }
                    }
                    if (leave > enter) {
                        if (enter <= 0.0) return -1;
                        hit.localPosition = p + direction * enter;
                        hit.normal = face;
                        hit.material = floor(encoded.r * 255.0 + 0.5) + 256.0 * floor(encoded.g * 255.0 + 0.5);
                        hit.emission = floor(encoded.b * 255.0 + 0.5) / 15.0;
                        return 1;
                    }
                }
            }
        }
        if (endT >= limit) return 0;
        // Stable tie handling: zero-length intervals are ignored on the next
        // iteration, so an edge contact cannot create a false shadow.
        if (nextT.x <= nextT.y && nextT.x <= nextT.z) {
            cell.x += advance.x;
            normal = vec3(-float(advance.x), 0.0, 0.0);
            nextT.x += delta.x;
        } else if (nextT.y <= nextT.z) {
            cell.y += advance.y;
            normal = vec3(0.0, -float(advance.y), 0.0);
            nextT.y += delta.y;
        } else {
            cell.z += advance.z;
            normal = vec3(0.0, 0.0, -float(advance.z));
            nextT.z += delta.z;
        }
        t = endT;
    }
    return -1;
}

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
