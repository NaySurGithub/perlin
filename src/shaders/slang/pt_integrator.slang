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
    // Stable surface sequence at native resolution. Only cycle samples when
    // the temporal resolver can reproject and reject disoccluded history.
    vec3 cell = floor((p - u_rayGrid.xyz + u_raySeed.xyz) * 8.0);
    vec3 q = fract(cell * vec3(0.1031, 0.1030, 0.0973));
    q += dot(q, q.yzx + 33.33);
    vec2 jitter = fract((q.xx + q.yz) * q.zy);
    return fract(jitter + u_raySeed.w * vec2(0.754877666, 0.569840296));
}
vec3 ptCosineSample(vec3 n, vec2 randomValue) {
    vec3 t = normalize(cross(abs(n.y) > 0.9 ? vec3(1.0, 0.0, 0.0) : vec3(0.0, 1.0, 0.0), n));
    vec3 b = cross(n,t);
    float phi = randomValue.x * 6.283185307;
    float r = sqrt(randomValue.y);
    return t * (r*cos(phi)) + b * (r*sin(phi)) + n * sqrt(max(0.0, 1.0-randomValue.y));
}
struct PtMaterial {
    vec3 albedo;
    float metallic;
    float roughness;
    float emission;
    vec3 tangentNormal;
};

PtMaterial ptMaterial(vec3 color, float tile, vec2 uv, float emission, bool primary) {
    PtMaterial m;
    m.albedo = ptDecode(color);
    int id = int(tile);
    int hint = int(texelFetch(s_tileFlags,int2(id & 255,id >> 8),0).r*255.0+0.5) >> 4;
    m.metallic = hint == 1 ? 1.0 : 0.0;
    m.roughness = hint == 1 ? 0.37 : (hint == 2 ? 0.26 : 1.0);
    m.emission = emission;
    m.tangentNormal = vec3(0.0,0.0,1.0);
    // No material texture access on the stock pack. Atlas layout in RayMaterials.hpp.
    [branch] if (u_rayGrid.w > 1.5 && id >= 0 && id < 8192) {
        int3 entry = int3(texelFetch(s_colortex14,int2(id & 1023,id >> 10),0).rgb*255.0+0.5);
        int2 pixel = int2(entry.x*16,8+entry.y*32) + int2(fract(uv)*16.0);
        if ((entry.z & 1) != 0) {
            vec3 mer = texelFetch(s_colortex14,pixel,0).rgb;
            m.metallic = mer.r;
            m.emission = mer.g;
            m.roughness = mer.b;
        }
        if (primary && (entry.z & 2) != 0) {
            vec3 n = texelFetch(s_colortex14,pixel+int2(0,16),0).rgb*2.0-1.0;
            m.tangentNormal = normalize(vec3(n.xy,max(n.z,0.08)));
        }
    }
    return m;
}

bool ptReflective(PtMaterial m) { return m.metallic > 0.02 || m.roughness < 0.75; }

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
    return ptMaterial(color,tile,uv,hit.emission,false);
}
vec3 ptShadowMap(vec3 world, vec3 n, vec3 L, mat4 matrix, vec4 info, int cascade) {
    if (info.w < 0.5) return vec3_splat(1.0);
    float texel = info.x * info.y;
    vec3 sc = mul(matrix, vec4(world+n*(texel*1.0+0.015),1.0)).xyz;
    if (any(sc.xy <= vec2_splat(0.0)) || any(sc.xy >= vec2_splat(1.0)) || sc.z < 0.0 || sc.z > 1.0) return vec3_splat(1.0);
    float bias = (0.025 + texel * (1.0 - max(dot(n,L),0.0))) / max(info.z,0.001);
    float depth = cascade == 0 ? texture2DLod(s_shadow,sc.xy,0.0).r :
                  (cascade == 1 ? texture2DLod(s_shadowB,sc.xy,0.0).r : texture2DLod(s_shadowEnt,sc.xy,0.0).r);
    // The voxel segment supplies the sharp contact edge. A single depth
    // comparison covers distant, unstreamed and moving shadow casters.
    if (depth < sc.z - bias) return vec3_splat(0.0);
    if (cascade == 2) return vec3_splat(1.0);
    vec4 glass = cascade == 0 ? texture2DLod(s_shadowTint,sc.xy,0.0)
                              : texture2DLod(s_shadowTintB,sc.xy,0.0);
    return glass.a < sc.z - bias ? glass.rgb : vec3_splat(1.0);
}
vec3 ptRasterVisibility(vec3 rel, vec3 n, vec3 L) {
    vec3 world = rel + u_camera.xyz;
    vec3 v = ptShadowMap(world,n,L,u_shadowMtx,u_shadowInfo,0);
    if (u_shadowInfoB.w > 0.0)
        v = mix(v,ptShadowMap(world,n,L,u_shadowMtxB,vec4(u_shadowInfoB.xyz,1.0),1),u_shadowInfoB.w);
    if (u_shadowInfoE.w > 0.5 && any(v > vec3_splat(0.0)))
        v *= ptShadowMap(world,n,L,u_shadowMtxE,u_shadowInfoE,2);
    return v;
}
vec3 ptVisibility(vec3 rel, vec3 n, vec3 L, bool detailed) {
    // A clear bounded ray never establishes visibility all the way to the sun.
    // Test the cached shadow maps first. Opaque shadow needs no DDA traversal.
    vec3 visibility = ptRasterVisibility(rel,n,L);
    if (!any(visibility > vec3_splat(0.0)) || u_rayGrid.w < 0.5) return visibility;
    if (!detailed && u_packEffects.w < 0.5 && u_shadowInfo.w > 0.5) return visibility;
    SoftwareRayHit blocker;
    int status = traceSoftwareRay(rel + n * 0.012, L, rayBudget(), blocker);
    return status == 1 ? vec3_splat(0.0) : visibility;
}

float ptFifth(float v) {
    float v2 = v*v;
    return v2*v2*v;
}

vec3 ptFresnel(PtMaterial m, float cosine) {
    vec3 f0 = mix(vec3_splat(0.045), m.albedo, m.metallic);
    return f0 + (vec3_splat(1.0)-f0) * ptFifth(1.0-clamp(cosine,0.0,1.0));
}

// Direct sun and moon sampling. The GGX lobe is evaluated in linear light,
// with Smith masking and Fresnel shared by direct and reflected paths.
vec3 ptDirect(vec3 rel, vec3 face, vec3 n, vec3 view, PtMaterial m, bool detailed) {
    vec3 L = ptSunDirection();
    float nl = dot(n,L);
    if (nl <= 0.0 || dot(face,L) <= 0.0 || L.y <= 0.0) return vec3_splat(0.0);
    vec3 vis = ptVisibility(rel,face,L,detailed);
    if (!any(vis > vec3_splat(0.0))) return vec3_splat(0.0);
    vec3 response = m.albedo;
    if (ptReflective(m)) {
        vec3 h = normalize(view + L);
        float nv = max(dot(n,view),0.001);
        float nh = clamp(dot(n,h),0.0,1.0);
        float alpha = max(0.045,m.roughness*m.roughness);
        float a2 = alpha*alpha;
        float d = nh*nh*(a2-1.0)+1.0;
        float k = 0.5*alpha;
        float smith = (nv*(1.0-k)+k)*(nl*(1.0-k)+k);
        vec3 F = ptFresnel(m,dot(h,view));
        response = response * (1.0-m.metallic) * (vec3_splat(1.0)-F)
                 + F * (0.25*a2/max(d*d*smith,0.000001));
    }
    return response * ptSunIrradiance() * (nl*vis);
}

// Resolve a local emitter by its actual face texture. Visibility is tested
// to the selected cell, so light behind an intervening wall cannot leak through.
vec3 ptBlockLight(vec3 rel, vec3 n, vec3 fallback, out int sampledCell) {
    sampledCell = -1;
    vec3 origin = rel + n*0.012;
    vec3 local = origin-u_rayGrid.xyz;
    if (u_rayGrid.w < 0.5 || any(local < vec3_splat(0.0)) || any(local >= vec3_splat(64.0)))
        return fallback;
    int3 brick = int3(local) / 4;
    int addr = 458752 + brick.x + 16*(brick.z + 16*brick.y);
    vec4 candidate = floor(texelFetch(s_colortex15,int2(addr%512,addr/512),0)*255.0+0.5);
    if (candidate.w < 0.5) return fallback;
    vec3 toLight = candidate.xyz+vec3_splat(0.5)-local;
    float d2 = dot(toLight,toLight);
    if (d2 < 0.26 || d2 >= 64.0 || dot(n,toLight) <= 0.0) return fallback;
    float dist = sqrt(d2);
    vec3 wi = toLight / dist;
    SoftwareRayHit hit;
    int status = traceSoftwareRay(origin,wi,dist,hit);
    if (status < 0) return fallback;
    float coverage = 1.0-smoothstep(4.0,8.0,dist);
    vec3 bounced = vec3_splat(0.0);
    if (status == 1 && hit.emission > 0.0 &&
        all(floor(hit.localPosition-hit.normal*0.001) == candidate.xyz)) {
        sampledCell = int(candidate.x + 64.0*(candidate.z + 64.0*candidate.y));
        PtMaterial emitter = ptHitMaterial(hit);
        float solidAngle = max(dot(n,wi),0.0)*max(dot(hit.normal,-wi),0.0)/max(0.75,d2);
        bounced = emitter.albedo * (emitter.emission * 3.5 * solidAngle);
    }
    return mix(fallback, fallback*0.20 + bounced, coverage);
}

int ptBounces() { return u_packEffects.w < 0.5 ? 1 : (u_packEffects.w < 1.5 ? 2 : 3); }

static const int ptDiffusePath = 0;
static const int ptReflectionPath = 1;
static const int ptTransmissionPath = 2;

// BSDF path throughput cancels the PDF of the cosine-weighted diffuse samples.
// Dielectrics sample one lobe per bounce. Only a specular chain sees the sun
// disk on escape because diffuse vertices sample the sun explicitly.
vec3 ptTraceRadiance(vec3 origin, vec3 direction, vec2 seed, float sky, int maxBounces,
                     int path, int sampledCell, out float firstDistance, out bool firstHit) {
    bool specular = path == ptReflectionPath;
    vec3 throughput = vec3_splat(1.0), radiance = vec3_splat(0.0);
    // Most diffuse energy comes from nearby surfaces. Keep the full
    // distance for mirrors and refraction, including on the lowest tier.
    float remaining = path == ptDiffusePath && maxBounces == 1 ? 7.0 : rayBudget();
    firstDistance = remaining;
    firstHit = false;
    [loop] for (int bounce=0; bounce<3; ++bounce) {
        if (bounce >= maxBounces || remaining <= 0.025) break;
        SoftwareRayHit hit;
        int status = traceSoftwareRay(origin,direction,remaining,hit);
        if (status != 1) {
            vec3 env = ptEnvironment(direction);
            if (specular) env += ptSunGlow(direction);
            radiance += throughput * env * sky * (status == 0 || specular ? 1.0 : 0.65);
            break;
        }
        remaining -= hit.distance;
        if (bounce == 0) { firstHit = true; firstDistance = hit.distance; }
        vec3 rel = u_rayGrid.xyz + hit.localPosition;
        PtMaterial m = ptHitMaterial(hit);
        if (m.emission > 0.0) {
            int3 cell = int3(floor(hit.localPosition-hit.normal*0.001));
            int index = cell.x + 64*(cell.z+64*cell.y);
            if (bounce > 0 || index != sampledCell)
                radiance += throughput * m.albedo * (m.emission * 3.5 * u_packSettings[1].y);
        }
        // A sunlit hit several blocks away must not produce a bright
        // isolated sample on a completely dark receiver.
        float access = specular || path == ptTransmissionPath ? 1.0 : smoothstep(0.0,0.16,sky);
        if (access > 0.0)
            radiance += throughput * ptDirect(rel,hit.normal,hit.normal,-direction,m,specular) * access;
        if (bounce+1 >= maxBounces) {
            // Close a truncated path with diffuse skylight. Unlit sides
            // in low-budget reflections used to go completely black.
            float hemi = 0.38 + 0.21*hit.normal.y;
            radiance += throughput * m.albedo * sky * hemi * (1.0-m.metallic) *
                        u_lightSky.rgb;
            break;
        }
        seed = fract(seed + vec2(0.754877666,0.569840296));
        specular = m.metallic > 0.5;
        if (!specular && ptReflective(m)) {
            float f = ptFresnel(m, -dot(direction,hit.normal)).r;
            specular = seed.x < f;
            if (!specular) seed.x = (seed.x-f)/max(0.00001,1.0-f);
        }
        if (specular) {
            if (m.metallic > 0.5) throughput *= ptFresnel(m,-dot(direction,hit.normal));
            direction = reflect(direction,hit.normal);
        } else {
            throughput *= m.albedo;
            direction = ptCosineSample(hit.normal,seed);
        }
        if (max(throughput.r,max(throughput.g,throughput.b)) < 0.015) break;
        origin = rel + hit.normal*0.012;
    }
    return radiance;
}

vec3 ptSurface(vec3 rel, vec3 face, vec3 n, PtMaterial m, vec2 light) {
    float sky = light.y * light.y;
    float range = length(rel);
    vec3 view = -rel/max(range,0.0001);
    vec3 direct = vec3_splat(0.0);
    if (sky > 0.001) direct = ptDirect(rel,face,n,view,m,true) * sky;
    float held = u_heldLight.x/15.0 * max(0.0,1.0-range/12.0);
    vec3 warm = vec3(1.0,0.56,0.23)*1.4;
    vec3 local = warm * (light.x*light.x*light.x);
    int sampledCell = -1;
    if ((light.x > 0.01 || u_rayGrid.w > 1.5) && range < 30.0 && m.metallic < 0.5)
        local = ptBlockLight(rel,face,local,sampledCell);
    local = max(local,warm*(held*held*held))*u_packSettings[1].y;
    // A small exposure floor preserves stone detail without applying outdoor
    // irradiance to enclosed spaces. Fade it out in lit areas.
    float dark = 1.0-smoothstep(0.0,0.24,max(light.x,light.y));
    vec3 floorLight = vec3(0.034,0.039,0.052) * dark * u_packEffects.x *
                      (0.82+0.18*face.y);
    vec3 base = u_lightSky.rgb * (0.78*sky+0.08*light.y) * (0.67+0.33*n.y);
    vec3 incoming = base;
    float strength = clamp(u_packEffects.z,0.0,1.0);
    float edge = u_rayGrid.w > 0.5 ? 1.0-smoothstep(20.0,30.0,range) : 0.0;
    int depth = ptBounces();
    vec2 rotation = vec2_splat(0.0);
    if (edge > 0.0 && (max(light.x,light.y)>0.0 || ptReflective(m))) rotation = ptSeed(rel);
    // An unlit cell has neither an environment nor
    // direct illumination to sample. Traced local emitters are handled above.
    float availability = smoothstep(0.0,0.18,max(light.x,light.y));
    if (strength*edge*availability > 0.0 && m.metallic < 0.99) {
        int samples = depth == 1 || range > 18.0 ? 1 : (depth == 2 || range > 10.0 ? 2 : 4);
        if (u_raySeed.w > 0.0) samples = min(samples,depth == 3 ? 2 : 1);
        vec3 total = vec3_splat(0.0);
        [loop] for (int i=0; i<samples; ++i) {
            vec2 seed = fract(rotation + vec2(float(i)/float(samples),float(i%2)*0.5 + float(i/2)*0.25));
            float travel;
            bool hit;
            vec3 path = ptTraceRadiance(rel+face*0.012,ptCosineSample(face,seed),seed,sky,depth,
                                        ptDiffusePath,sampledCell,travel,hit);
            // On an unobstructed diffuse path most of the sky integral is
            // known. Limit variance from occasional bright horizon samples.
            total += hit ? path : mix(base, path, 0.24);
        }
        vec3 indirect = total/float(samples);
        // Suppress rare bright indirect hits without clipping primary emitters.
        // Temporal resolves accumulate a larger share of the traced estimate.
        float peak = ptLuminance(indirect);
        float knee = 0.012 + 0.24*availability + ptLuminance(base+local);
        indirect *= (knee + 0.16*max(peak-knee,0.0)) / max(knee,peak);
        // Native one-sample shading has no temporal filter. Use the
        // hemispherical estimate as a prior until more paths are available.
        float confidence = u_raySeed.w > 0.0 ? 0.78 : float(samples)/(float(samples)+2.4);
        incoming = mix(base,indirect,strength*edge*confidence*availability);
    }
    vec3 diffuse = m.albedo * (incoming + local + floorLight) * (1.0-m.metallic);
    if (ptReflective(m)) {
        vec3 R = reflect(-view,n);
        float blur = m.roughness*m.roughness;
        vec3 gloss = ptEnvironment(R)*sky;
        if (u_raySeed.w > 0.0 && blur > 0.001) {
            vec3 roughRay = normalize(R + ptCosineSample(R,rotation)*blur);
            if (dot(roughRay,face) > 0.0) R = roughRay;
        }
        if (edge > 0.0 && u_packSettings[2].x > 0.5 && dot(R,face)>0.0) {
            float travel;
            bool hit;
            vec3 reflected = ptTraceRadiance(rel+face*0.012,R,rotation,sky,depth,ptReflectionPath,-1,travel,hit);
            gloss = mix(gloss,reflected,edge);
        }
        gloss = mix(gloss,base+local,blur) + floorLight;
        vec3 F = ptFresnel(m,dot(n,view));
        diffuse = diffuse * (vec3_splat(1.0)-F) + gloss * F;
    }
    return direct + diffuse + m.albedo * m.emission * (4.0*u_packSettings[1].y);
}

// Integrate single scattering along the camera ray using the existing
// shadow maps. Use a fixed stratification without temporal reconstruction.
vec3 ptAerial(vec3 radiance, vec3 rel, float sky) {
    float d = length(rel);
    vec3 dir = rel / max(0.0001,d);
    float fog = max(saturate((d-u_fogEnv.x)*u_fogSky.z),
                    saturate((max(length(rel.xz),abs(rel.y))-u_fogEnv.z)*u_fogSky.w));
    if (u_skyParams.w > 0.5)
        return mix(ptDisplay(radiance),u_fogColor.rgb,fog*u_fogColor.a);
    float amount = u_packEffects.y*sky;
    if (amount > 0.001 && d > 3.0) {
        float scattering = (1.0-exp2(-0.0024*(d-3.0)*(1.0+ptRain()))) * amount;
        vec3 haze = u_lightSky.rgb;
        vec3 L = ptSunDirection();
        float forward = saturate(dot(dir,L));
        if (u_packEffects.w >= 0.5 && u_shadowInfo.w > 0.5 && forward > 0.4) {
            vec3 visibility = vec3_splat(0.0);
            int taps = u_packEffects.w > 1.5 ? 6 : 3;
            [loop] for (int i=0;i<taps;++i) {
                vec3 p = u_camera.xyz + rel*((float(i)+0.5)/float(taps));
                visibility += ptShadowMap(p,vec3_splat(0.0),L,u_shadowMtx,u_shadowInfo,0);
            }
            haze += ptSunIrradiance() * visibility * (pow(forward,8.0)/float(taps));
        }
        radiance = mix(radiance,haze,saturate(scattering));
    }
    if (fog > 0.0) radiance = mix(radiance,ptEnvironment(dir),fog*u_fogColor.a);
    return ptDisplay(radiance);
}
