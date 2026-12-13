// conduit:optional-program
#include "pt_environment.slang"
struct Vertex { [[vk::location(0)]] vec3 p : TEXCOORD0; };
struct Varying { float4 position : SV_Position; [[vk::location(0)]] vec3 direction : TEXCOORD0; };
[shader("vertex")]
Varying vsMain(Vertex v) {
    Varying o;
    vec3 p=v.p;
    float r=length(p.xz);
    if (p.y>0.0 && r>1.0) p.y=-r*0.3;
    o.position=mul(u_mvp,vec4(p,1.0));
    o.position.z=0.0;
    o.direction=p;
    return o;
}
[shader("fragment")]
float4 fsMain(Varying v) : SV_Target {
    vec3 d=normalize(v.direction);
    if (u_skyParams.z < 0.5) return vec4(u_fogColor.rgb,1.0);
    return vec4(ptSkyDisplay(d),1.0);
}
