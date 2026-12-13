#pragma once
// Hybrid software ray transport: raster primary visibility, world-space
// direct visibility, diffuse environment/one-bounce transport, and specular rays.
vec3 rtSurface(vec3 albedo, vec3 n, vec3 shadingNormal, vec3 rel, vec2 light, float foliage, float emission,
               vec3 sunLight, vec3 skyLight, float material)
{
    vec3 L = lightDirection();
    float sky = clamp(light.y, 0.0, 1.0);
    float outside = smoothstep(0.35, 0.92, sky);
    float ndl = dot(shadingNormal, L);
    float leaf = clamp(foliage * S_FOLIAGE, 0.0, 1.0);
    float facing = mix(max(ndl, 0.0), 0.28 + 0.72 * abs(ndl), leaf);
    float d2 = dot(rel, rel);
    bool canTrace = u_rayGrid.w > 0.5 && d2 < 900.0 && leaf < 0.5;
    vec3 glass = vec3_splat(1.0);
    float visible = 0.0;
    VV_BRANCH if (outside > 0.0 && facing > 0.0 && L.y > 0.0) {
        // Keep raster coverage for distant geometry, entities and unsupported
        // shapes. A confirmed voxel occluder always blocks the direct term.
        int result = -1;
        if (canTrace) {
            SoftwareRayHit blocker;
            result = traceSoftwareRay(rel + n * 0.035, L, rayBudget(), blocker);
        }
        if (result != 1) visible = rasterVisibility(rel, n, L, glass);
        visible *= outside;
    }
    vec3 direct = sunLight * glass * facing * visible * 1.05 * smoothstep(0.0, 0.08, L.y);
    float hemi = 0.5 + 0.5 * n.y;
    vec3 indirect = skyLight * sky * sky * (0.12 + 0.28 * hemi);
    // Only one diffuse ray per nearby surface. At low quality this is a short
    // visibility query; the other presets also shade the hit's material.
    VV_BRANCH if (canTrace && d2 < 196.0 && u_packEffects.z > 0.01) {
        indirect = softwareIndirect(rel, n, L, indirect, sky, u_packEffects.z);
    }
    vec3 hdr = albedo * (direct + indirect + localBlockLighting(n, rel, light.x) + vec3_splat(0.003 * S_NIGHT + emission * 4.0));
    VV_BRANCH if (material > 0.5 && S_REFLECTIONS > 0.5 && d2 > 0.001) {
        vec3 V = -normalize(rel);
        vec3 R = reflect(-V, shadingNormal);
        bool metallic = material < 1.5;
        vec3 F0 = metallic ? mix(vec3_splat(0.45), albedo, 0.75) : vec3_splat(0.04);
        float g = 1.0 - clamp(dot(V, shadingNormal), 0.0, 1.0);
        float g2 = g * g;
        vec3 F = mix(F0, vec3_splat(1.0), g2 * g2 * g);
        vec3 reflected = skyLight * sky * sky * (0.18 + 1.25 * max(R.y, 0.0));
        if (canTrace && d2 < 576.0) {
            SoftwareRayHit surface;
            if (traceSoftwareRay(rel + n * 0.035, R, rayBudget(), surface) == 1)
                reflected = softwareRayRadiance(surface, L);
        }
        float gloss = vvPow(max(dot(R, L), 0.0), metallic ? 90.0 : 160.0);
        hdr = hdr * (vec3_splat(1.0) - F * (metallic ? 0.85 : 0.4)) + F * (reflected + sunLight * visible * gloss * 2.0);
    }
    return vvTonemap(hdr);
}
