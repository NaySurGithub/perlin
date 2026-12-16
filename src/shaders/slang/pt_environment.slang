#pragma once
#include "pt_resources.slang"
// Original linear radiance sky + photographic display transform. Sun and sky
// are independent of Vibrant Visuals' color treatment and grading.
float ptLuminance(vec3 x) { return dot(x, vec3(0.2126, 0.7152, 0.0722)); }
vec3 ptDecode(vec3 x) {
    x = clamp(x, 0.0, 1.0);
    return mix(x / 12.92, pow((x + 0.055) / 1.055, vec3_splat(2.4)),
               step(vec3_splat(0.04045), x));
}
vec3 ptEncode(vec3 x) {
    x = max(x, vec3_splat(0.0));
    return mix(12.92 * x, 1.055 * pow(x, vec3_splat(1.0 / 2.4)) - 0.055,
               step(vec3_splat(0.0031308), x));
}
float ptDaylight() { return smoothstep(-0.13, 0.11, u_sunDir.y); }
float ptRain() { return clamp((1.0 - u_time.y) * 2.0, 0.0, 1.0); }
vec3 ptSunDirection() { return u_sunDir.y < 0.0 ? -u_sunDir.xyz : u_sunDir.xyz; }
vec3 ptSunIrradiance() {
    float altitude = u_sunDir.y;
    float warm = smoothstep(0.0, 0.48, altitude);
    vec3 day = mix(vec3(1.0, 0.53, 0.25), vec3(1.0, 0.94, 0.82), warm) * 2.6;
    vec3 moon = vec3(0.18, 0.24, 0.42) * u_packSettings[6].w;
    return mix(moon * smoothstep(0.0, 0.13, -altitude), day * smoothstep(-0.02, 0.09, altitude), step(0.0, altitude)) *
           u_packSettings[0].w * mix(1.0, 0.18, ptRain());
}
vec3 ptEnvironment(vec3 dir) {
    float h = max(dir.y, 0.0);
    float altitude = u_sunDir.y;
    float dusk = 1.0 - smoothstep(0.02, 0.32, abs(altitude));
    vec3 zenith = vec3(0.16, 0.28, 0.51);
    vec3 horizon = vec3(0.66, 0.74, 0.83);
    vec3 sky = mix(horizon, zenith, pow(h, 0.48));
    sky = mix(sky, vec3(0.60, 0.26, 0.12), dusk * (1.0 - h) * 0.48);
    vec3 night = mix(vec3(0.014, 0.021, 0.039), vec3(0.003, 0.007, 0.017), h) * u_packSettings[6].w;
    sky = mix(night, sky, ptDaylight());
    sky = mix(sky, vec3_splat(ptLuminance(sky) * 0.74), ptRain());
    return sky * u_packSettings[1].x;
}
vec3 ptDisplay(vec3 radiance) {
    vec3 x = max(radiance, vec3_splat(0.0)) * exp2(u_packSettings[0].x);
    // Hue-preserving shoulder; no artificial saturation or hard RGB clipping.
    x /= 1.0 + 0.55 * ptLuminance(x);
    x /= max(1.0, max(x.r, max(x.g, x.b)));
    return clamp(ptEncode(x), 0.0, 1.0);
}
vec3 ptSunGlow(vec3 dir) {
    float s = clamp(dot(dir,ptSunDirection()),0.0,1.0);
    float disk = smoothstep(0.99983,0.99994,s);
    float dusk = 1.0-smoothstep(0.02,0.34,abs(u_sunDir.y));
    float halo = pow(s,64.0)*0.16 + dusk*pow(s,8.0)*0.30;
    return ptSunIrradiance() * (disk*9.0 + halo);
}
vec3 ptSkyDisplay(vec3 dir) {
    return ptDisplay(ptEnvironment(dir)+ptSunGlow(dir));
}
