#pragma once
#include "pt_terrain.slang"
// Continue beyond the local voxel volume against the opaque scene.
// Work in camera-relative coordinates even far from the world origin.
// Validate the reversed-Z crossing to reject silhouettes and sky holes.
bool ptDistantReflection(vec3 origin, vec3 ray, out vec3 result) {
    result = vec3_splat(0.0);
    vec4 start = mul(u_terrainClipFromRelative,vec4(origin,1.0));
    vec4 stepClip = mul(u_terrainClipFromRelative,vec4(ray,0.0));
    float nearT = 0.0;
    float farT = 0.0;
    float t = 1.0;
    int taps = u_packEffects.w < 0.5 ? 7 : (u_packEffects.w < 1.5 ? 10 : 14);
    [loop] for (int i=0; i<18; ++i) {
        vec4 clip = start + stepClip*t;
        if (clip.w <= 0.001 || any(abs(clip.xy) >= vec2_splat(clip.w))) break;
        vec3 ndc = clip.xyz / clip.w;
        vec2 uv = ndc.xy*vec2(0.5,u_sceneInfo.z > 0.5 ? 0.5 : -0.5)+vec2_splat(0.5);
        float depth = texture2DLod(s_sceneDepth,uv,0.0).r;
        bool behind = depth > 0.000001 && depth >= ndc.z;
        if (behind) {
            if (nearT <= 0.0) break;
            farT = t;
            if (depth-ndc.z <= max(ndc.z*0.055,0.000005)) {
                result = ptSceneRadiance(uv);
                return true;
            }
        } else nearT=t;
        if (farT>0.0) t=(nearT+farT)*0.5;
        else {
            if(i+1>=taps) break;
            t *= taps==7 ? 2.15 : (taps==10 ? 1.68 : 1.45);
        }
    }
    return false;
}

vec4 ptWater(PtVarying v) {
    bool water=abs(v.tile-u_tiles.x)<0.5 || abs(v.tile-u_tiles.z)<0.5;
    if (!water || u_skyParams.z < 0.5) return ptTerrain(v,2);
    vec3 geometric=ptNormal(v.rel);
    vec3 n=geometric;
    vec3 view=normalize(v.rel);
    bool underwater = u_skyParams.w > 0.5 && u_skyParams.w < 1.5;
    if (abs(geometric.y) > 0.5) {
        vec2 p=v.rel.xz+u_camera.xz;
        float t=u_time.x;
        float waves=u_packSettings[5].x * (1.0+ptRain())/(1.0+0.018*length(v.rel));
        vec2 slope = vec2(0.48,0.88)*cos(dot(p,vec2(1.53,2.81))+t*0.83)
                   + vec2(-0.73,0.29)*sin(dot(p,vec2(-5.2,2.06))-t*1.25);
        n=normalize(n+vec3(slope.x,0.0,slope.y)*(0.018*waves));
    }
    float c=clamp(dot(-view,n),0.0,1.0), g=1.0-c;
    float fresnel=0.02037+0.97963*g*g*g*g*g; // dielectric IOR=1.333
    vec3 reflectedDirection=reflect(view,n);
    vec3 refractedDirection=refract(view,n,underwater ? 1.333 : 1.0/1.333);
    float sky=v.light.y*v.light.y;
    vec2 seed=ptSeed(v.rel);
    float reflDistance, transDistance; bool reflectedHit, transmittedHit;
    float edge = 1.0-smoothstep(24.0,36.0,length(v.rel));
    vec3 reflection=ptEnvironment(reflectedDirection)*sky;
    if (u_packSettings[2].x>0.5 && (u_rayGrid.w<0.5 || edge<1.0))
        reflection+=ptSunGlow(reflectedDirection)*sky;
    reflectedHit=false;
    if (u_packSettings[2].x>0.5 && u_rayGrid.w>0.5 && edge>0.0 && dot(reflectedDirection,geometric)>0.0) {
        vec3 traced=ptTraceRadiance(v.rel+geometric*0.012,reflectedDirection,seed,sky,ptBounces(),ptReflectionPath,-1,reflDistance,reflectedHit);
        reflection=mix(reflection,traced,edge);
    }
    if (u_packSettings[2].x>0.5 && u_sceneInfo.x>0.5 && (u_packEffects.w>=0.5 || fresnel>0.14) &&
        (!reflectedHit || edge<1.0) && !underwater && fresnel>0.035 && reflectedDirection.y>0.0) {
        vec3 distant;
        if (ptDistantReflection(v.rel+geometric*0.025, reflectedDirection, distant)) {
            reflection=mix(reflection,distant,reflectedHit ? 1.0-edge : 1.0);
            reflectedHit=true;
        }
    }
    vec3 transmitted=vec3_splat(0.0);
    transDistance=16.0;
    transmittedHit=false;
    if (dot(refractedDirection,refractedDirection)>0.5 && !underwater && u_rayGrid.w>0.5 && dot(v.rel,v.rel)<1000.0)
        transmitted=ptTraceRadiance(v.rel-geometric*0.012,refractedDirection,fract(seed+0.37),sky,ptBounces()==3 ? 2 : 1,ptTransmissionPath,-1,transDistance,transmittedHit);
    // Retain underwater terrain beyond the refraction volume.
    if (!transmittedHit && u_sceneInfo.x>0.5) {
        // Solve depth = (a.z + k*b.z)/(a.w + k*b.w) on this view ray.
        // Using the same relative matrix as rasterization avoids cancellation
        // at large world coordinates, including jittered projections.
        vec4 a=mul(u_terrainClipFromRelative,vec4(0.0,0.0,0.0,1.0));
        vec4 b=mul(u_terrainClipFromRelative,vec4(v.rel,0.0));
        vec2 ndc=(a.xy+b.xy)/max(a.w+b.w,0.0001);
        vec2 uv=ndc*vec2(0.5,u_sceneInfo.z>0.5 ? 0.5 : -0.5)+vec2_splat(0.5);
        float depth=texture2DLod(s_sceneDepth,uv,0.0).r;
        transmitted=ptSceneRadiance(uv);
        float denom=depth*b.w-b.z;
        if (depth>0.00001 && abs(denom)>0.0000001)
            transDistance=clamp(((a.z-depth*a.w)/denom-1.0)*length(v.rel),0.0,48.0);
    }
    float clarity=max(u_packSettings[4].w,0.25);
    // Daylight crosses the water on its way to the bottom as well as on
    // its way back to the eye. Estimate the incoming leg under a flat surface.
    float column=transDistance*max(0.0,-refractedDirection.y);
    float sunCos=abs(ptSunDirection().y);
    float inWaterCos=sqrt(0.4375+0.5625*sunCos*sunCos);
    float incoming=underwater ? 0.0 : column*ptDaylight()*sky/inWaterCos;
    vec3 absorption=exp(-vec3(0.235,0.095,0.068)*(transDistance+incoming)/clarity);
    vec3 scatter=vec3(0.017,0.083,0.104)*(0.25+0.75*sky);
    // Approximate the change in projected light footprint from the
    // curvature of the same two waves that perturb the water normal.
    if (!underwater && u_packEffects.w>=0.5 && column>0.05 && column<12.0 && sky>0.01) {
        vec2 bed = v.rel.xz+u_camera.xz+refractedDirection.xz*transDistance;
        vec2 p = bed + ptSunDirection().xz*(0.75*column/inWaterCos);
        float a = -sin(dot(p,vec2(1.53,2.81))+u_time.x*0.83)*3.2;
        float b = cos(dot(p,vec2(-5.2,2.06))-u_time.x*1.25)*4.4;
        float focus=0.018*u_packSettings[5].x*column*(1.0/inWaterCos-0.75);
        float area=(1.0+a*focus)*(1.0+b*focus);
        float intensity=clamp(1.0/max(area,0.4),0.55,2.5);
        float sun=ptDaylight()*sky*(1.0-ptRain())*sunCos*(1.0-smoothstep(5.0,12.0,column));
        transmitted*=mix(1.0,intensity,sun);
    }
    vec3 body=transmitted*absorption+scatter*(vec3_splat(1.0)-absorption);
    if (dot(refractedDirection,refractedDirection)<0.5) fresnel=1.0;
    vec3 L=ptSunDirection();
    vec3 sparkle=vec3_splat(0.0);
    float alignment=dot(reflectedDirection,L);
    if (alignment>0.945 && sky>0.001 && !reflectedHit)
        sparkle=pow(min(alignment,1.0),180.0)*ptVisibility(v.rel,geometric,L,true);
    vec3 radiance=mix(body,reflection,fresnel)+ptSunIrradiance()*sparkle*0.12*sky;
    return vec4(ptAerial(radiance,v.rel,v.light.y),1.0);
}
