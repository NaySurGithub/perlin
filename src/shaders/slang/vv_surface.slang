#pragma once
// Original forward lighting inspired by the visual reference, not its code.
// Work in linear radiance until the display transform. Preserve biome color and AO.
vec3 vibrantSurface(vec3 albedo, vec3 n, vec3 shadingNormal, vec3 rel, vec2 light, float foliage, float emission,
                    vec3 sunLight, vec3 skyLight, float material)
{
    vec3 L = lightDirection();
    float ndl = dot(shadingNormal, L);
    float sky = clamp(light.y, 0.0, 1.0);
    float outside = smoothstep(0.45, 0.96, sky);
    float day = vvDay();
    float leaf = clamp(foliage * S_FOLIAGE, 0.0, 1.0);
    float facing = mix(max(ndl, 0.0), 0.32 + 0.68 * abs(ndl), leaf);
    vec3 glass = vec3_splat(1.0);
    float visibility = 0.0;
    VV_BRANCH if (outside > 0.0 && facing > 0.0 && L.y > 0.0) {
        visibility = rasterVisibility(rel, n, L, glass) * outside;
        if (S_CLOUD_SHADOWS > 0.5) visibility *= vvCloudShadow(rel + u_camera.xyz);
    }
    // Cool sky fill and warm ground bounce keep shaded areas legible without
    // flattening the difference between sunlight and shadow.
    float hemi = 0.5 + 0.5 * n.y;
    vec3 ambient = skyLight * sky * sky * mix(vec3(0.25, 0.27, 0.31), vec3(0.67, 0.72, 0.82), hemi);
    ambient += sunLight * (0.075 * sky * sky * (0.30 + 0.70 * (1.0 - hemi)) * u_packEffects.z);
    ambient += vec3(0.008, 0.010, 0.018) * S_NIGHT;
    vec3 direct = sunLight * glass * facing * visibility * smoothstep(0.0, 0.10, L.y) * 0.86;
    if (leaf > 0.0 && visibility > 0.0) {
        float through = max(dot(normalize(rel), L), 0.0);
        direct += sunLight * glass * leaf * visibility * (0.12 + 0.24 * through * through) * day;
    }
    if (vvUnderwater() > 0.5) {
        float depth = max(u_dynParams.z - rel.y, 0.0);
        direct *= exp(-0.12 * depth) * (0.55 + 1.6 * vvCaustics(rel + u_camera.xyz, u_time.x) * max(n.y, 0.0));
    }
    vec3 hdr = albedo * (direct + ambient + localBlockLighting(n, rel, light.x) + vec3_splat(emission * 3.0));
    VV_BRANCH if (material > 0.5 && S_REFLECTIONS > 0.5 && dot(rel, rel) > 0.001) {
        vec3 V = -normalize(rel);
        vec3 R = reflect(-V, shadingNormal);
        float grazing = 1.0 - clamp(dot(shadingNormal, V), 0.0, 1.0);
        float f2 = grazing * grazing;
        vec3 F0 = material < 1.5 ? mix(vec3_splat(0.15), albedo, 0.65) : vec3_splat(0.035);
        vec3 F = mix(F0, vec3_splat(1.0), f2 * f2 * grazing);
        vec3 environment = skyLight * sky * sky * (0.24 + 0.94 * max(R.y, 0.0));
        float gloss = vvPow(max(dot(R, L), 0.0), material < 1.5 ? 42.0 : 100.0);
        hdr = hdr * (vec3_splat(1.0) - F * 0.42) + F * (environment + sunLight * glass * gloss * visibility * 1.15);
    }
    return vvTonemap(hdr);
}
