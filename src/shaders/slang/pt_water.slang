#pragma once
#include "pt_terrain.slang"
vec2 ptScreenUv(vec3 world) {
    vec4 clip=mul(u_mvp,vec4(world,1.0));
    vec2 ndc=clip.xy/max(abs(clip.w),0.0001);
    return vec2(ndc.x*0.5+0.5,u_sceneInfo.z > 0.5 ? ndc.y*0.5+0.5 : 0.5-ndc.y*0.5);
}
vec3 ptBehind(vec2 uv,float depth) {
    vec2 ndc=vec2(uv.x*2.0-1.0,u_sceneInfo.z > 0.5 ? uv.y*2.0-1.0 : 1.0-uv.y*2.0);
    vec4 p=mul(u_invMvp,vec4(ndc,u_sceneInfo.y > 0.5 ? depth*2.0-1.0 : depth,1.0));
    return p.xyz/(abs(p.w)>0.00001 ? p.w : 0.00001);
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
        float waves=u_packSettings[5].x;
        n=normalize(n+vec3(0.045*cos(p.x*1.65+p.y*0.81+t*0.75),0.0,
                          0.055*sin(p.y*1.42-p.x*0.77-t*0.6))*waves);
    }
    float c=clamp(dot(-view,n),0.0,1.0), g=1.0-c;
    float fresnel=0.02037+0.97963*g*g*g*g*g; // dielectric IOR=1.333
    vec3 reflectedDirection=reflect(view,n);
    vec3 refractedDirection=refract(view,n,underwater ? 1.333 : 1.0/1.333);
    float sky=v.light.y*v.light.y;
    vec2 seed=ptSeed(v.rel);
    float reflDistance, transDistance; bool reflectedHit, transmittedHit;
    vec3 reflection=ptEnvironment(reflectedDirection)*sky;
    float edge = 1.0-smoothstep(24.0,36.0,length(v.rel));
    reflectedHit=false;
    if (u_packSettings[2].x>0.5 && u_rayGrid.w>0.5 && edge>0.0 && dot(reflectedDirection,geometric)>0.0) {
        vec3 traced=ptTraceRadiance(v.rel+geometric*0.012,reflectedDirection,seed,sky,ptBounces(),true,-1,reflDistance,reflectedHit);
        reflection=mix(reflection,traced,edge);
    }
    vec3 transmitted=vec3_splat(0.0);
    transDistance=16.0;
    transmittedHit=false;
    if (dot(refractedDirection,refractedDirection)>0.5 && !underwater && u_rayGrid.w>0.5 && dot(v.rel,v.rel)<1000.0)
        transmitted=ptTraceRadiance(v.rel-geometric*0.012,refractedDirection,fract(seed+0.37),sky,min(ptBounces(),2),false,-1,transDistance,transmittedHit);
    // Raster scene copy is only a fallback for unavailable refracted geometry;
    // reflections themselves are never screen-space.
    if (!transmittedHit && u_sceneInfo.x>0.5) {
        vec2 uv=clamp(ptScreenUv(v.rel+u_camera.xyz),vec2_splat(0.001),vec2_splat(0.999));
        float depth=texture2DLod(s_sceneDepth,uv,0.0).r;
        transmitted=ptDecode(texture2DLod(s_sceneColor,uv,0.0).rgb);
        if (depth>0.00001) transDistance=clamp(length(ptBehind(uv,depth)-u_camera.xyz)-length(v.rel),0.0,48.0);
    }
    float clarity=max(u_packSettings[4].w,0.25);
    vec3 absorption=exp(-vec3(0.34,0.095,0.055)*transDistance/clarity);
    vec3 scatter=vec3(0.015,0.09,0.10)*(0.25+0.75*sky);
    vec3 body=transmitted*absorption+scatter*(vec3_splat(1.0)-absorption);
    if (dot(refractedDirection,refractedDirection)<0.5) fresnel=1.0;
    vec3 L=ptSunDirection();
    float sparkle=0.0;
    float alignment=dot(reflectedDirection,L);
    if (alignment>0.945 && sky>0.001 && !reflectedHit)
        sparkle=pow(min(alignment,1.0),180.0)*ptVisibility(v.rel,geometric,L,true);
    vec3 radiance=mix(body,reflection,fresnel)+ptSunIrradiance()*sparkle*0.12*sky;
    return vec4(ptAerial(ptDisplay(radiance),v.rel),1.0);
}
