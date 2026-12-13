#pragma once
#include "pt_integrator.slang"
#include "block_sampling.slang"
struct PtVertex {
    [[vk::location(0)]] vec3 position : TEXCOORD0;
    [[vk::location(1)]] vec4 normal : TEXCOORD1;
    [[vk::location(2)]] vec4 color : TEXCOORD2;
    [[vk::location(4)]] vec2 uv : TEXCOORD4;
    [[vk::location(5)]] vec4 lightTile : TEXCOORD5;
};
struct PtVarying {
    float4 position : SV_Position;
    [[vk::location(0)]] vec3 rel : TEXCOORD0;
    [[vk::location(1)]] vec4 color : TEXCOORD1;
    [[vk::location(2)]] vec2 uv : TEXCOORD2;
    [[vk::location(3)]] vec2 light : TEXCOORD3;
    [[vk::location(4)]] nointerpolation float tile : TEXCOORD4;
};
PtVarying ptVertex(PtVertex v) {
    PtVarying o;
    o.rel=v.position-u_camera.xyz;
    o.position=mul(u_terrainClipFromRelative,vec4(o.rel,1.0));
    o.uv=v.uv;
    o.color=vec4(clamp(v.color.rgb/(v.normal.w > 0.001 ? v.normal.w : 1.0),0.0,1.0),v.color.a);
    o.light=clamp(floor(v.lightTile.xy*255.0+0.5)/240.0,0.0,1.0);
    o.tile=floor(v.lightTile.z*255.0+0.5)+256.0*floor(v.lightTile.w*255.0+0.5);
    return o;
}
vec4 ptTerrain(PtVarying v, int layer) {
    vec4 tex=sampleBlock(v.uv,v.tile);
    float alpha=tex.a*v.color.a;
    if (layer == 1 && alpha < 0.5) discard;
    if (layer == 2 && alpha < 0.001) discard;
    vec3 n=ptNormal(v.rel);
    float lava=max(step(abs(v.tile-u_tiles.y),0.5),step(abs(v.tile-u_tiles.w),0.5));
    PtMaterial m=ptMaterial(tex.rgb*v.color.rgb,floor(ptTileFlags(v.tile)/16.0),lava);
    if (u_skyParams.z < 0.5) {
        vec2 lm=clamp(v.light*240.0/256.0+vec2_splat(0.5/16.0),vec2_splat(0.5/16.0),vec2_splat(15.5/16.0));
        return vec4(ptDisplay(m.albedo*(ptDecode(texture2DLod(s_lightmap,lm,0.0).rgb)*1.5+vec3_splat(m.emission*4.0))),alpha);
    }
    vec3 color=ptDisplay(ptSurface(v.rel,n,m,v.light));
    return vec4(ptAerial(color,v.rel),layer == 2 ? alpha : 1.0);
}
