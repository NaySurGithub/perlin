#include "compat.slang"

UNIFORMS_BEGIN
    vec4 u_post;
    vec4 u_bloom;
    vec4 u_postFx;
    vec4 u_aaSize;
    vec4 u_blurOffsets;
    vec4 u_blurWeights;
    vec4 u_viewRect;
    vec4 u_modColor;
    vec4 u_modTint;
    vec4 u_modExtra;
    vec4 u_modEnabled;
UNIFORMS_END

SAMPLER2D(s_cur, 28, 29);
SAMPLER2D(s_hist, 30, 31);
SAMPLER2D(s_bloom, 32, 33);
SAMPLER2D(s_depth, 34, 35);
#include "edge_aa.slang"
#include "post_dither.slang"

// The world depth is reversed-Z, which is affine in screen space across any
// plane, so inside one face its second difference is zero up to rounding.
// Creases between faces and silhouettes are not. Only those pixels are
// anti-aliased; texture detail inside a face is never filtered.
float perlinAADepth(vec2 uv)
{
    return texture2DLod(s_depth, clamp(uv, vec2_splat(0.0), vec2_splat(1.0)), 0.0).x;
}

bool perlinGeometryEdge(vec2 uv, vec2 texel)
{
    float c = perlinAADepth(uv);
    float bend = 0.0;
    float scale = c;
    // Skip an axis at the screen border instead of reading a clamped
    // neighbour, which would turn every sloped face into an edge there.
    [branch] if (uv.x > texel.x && uv.x < 1.0 - texel.x)
    {
        float w = perlinAADepth(uv - vec2(texel.x, 0.0));
        float e = perlinAADepth(uv + vec2(texel.x, 0.0));
        bend = abs(w + e - 2.0 * c);
        scale = max(scale, max(w, e));
    }
    [branch] if (uv.y > texel.y && uv.y < 1.0 - texel.y)
    {
        float n = perlinAADepth(uv - vec2(0.0, texel.y));
        float s = perlinAADepth(uv + vec2(0.0, texel.y));
        bend = max(bend, abs(n + s - 2.0 * c));
        scale = max(scale, max(n, s));
    }
    // Relative to the nearest depth, so the test holds at every distance. The
    // cleared background is 0 everywhere and never counts as an edge.
    return bend > scale * 1.0e-4;
}

struct VsIn
{
    [[vk::location(0)]] vec3 a_position : TEXCOORD0;
};
struct VsOut
{
    float4 clipPosition : SV_Position;
    [[vk::location(0)]] vec2 v_texcoord0 : TEXCOORD0;
};
struct FsIn
{
    float4 fragCoord : SV_Position;
    [[vk::location(0)]] vec2 v_texcoord0 : TEXCOORD0;
};

namespace vs_stage
{
static vec4 gl_Position;
static vec3 a_position;
static vec2 v_texcoord0;

void stageMain()
{
    gl_Position = vec4(a_position.xy, 0.0, 1.0);
    vec2 uv = a_position.xy * 0.5 + 0.5;
    uv.y = u_post.y > 0.5 ? uv.y : 1.0 - uv.y;
    v_texcoord0 = uv;
}
}

namespace fs_stage
{
static vec4 gl_FragColor;
static vec4 gl_FragCoord;
static vec2 v_texcoord0;

vec3 applyModColor(vec3 color, vec2 uv) {
    [branch] if (u_modEnabled.x < 0.5) return color;
    color=(color-vec3_splat(0.5))*u_modColor.y+vec3_splat(0.5+u_modColor.x);
    float gray=dot(color,vec3(0.2126,0.7152,0.0722));
    color=mix(vec3_splat(gray),color,u_modColor.z*(1.0-u_modExtra.z));
    color=pow(max(color,vec3_splat(0.0)),vec3_splat(1.0/u_modColor.w));
    color=mix(color,u_modTint.rgb,u_modTint.a);
    float radius=length((uv-vec2_splat(0.5))*2.0);
    color*=1.0-u_modExtra.x*smoothstep(u_modExtra.y,1.5,radius);
    return mix(color,vec3_splat(1.0)-color,u_modExtra.w);
}
void stageMain()
{
    [branch] if (u_post.z > 0.01)
    {
        vec2 texel = vec2(1.0 / u_viewRect.z, 1.0 / u_viewRect.w);
        vec2 axis = u_post.w < 0.5 ? vec2(texel.x, 0.0) : vec2(0.0, texel.y);
        // At matching resolutions the nine original linear samples can be
        // expressed as a discrete symmetric kernel, then combined into up
        // to three bilinear pairs. CPU computes weights once per frame.
        [branch] if (u_postFx.z > 0.5)
        {
            vec3 fast = texture2D(s_cur, v_texcoord0).rgb * u_blurWeights.x;
            vec2 d = axis * u_blurOffsets.y;
            fast += (texture2D(s_cur, v_texcoord0 + d).rgb + texture2D(s_cur, v_texcoord0 - d).rgb) * u_blurWeights.y;
            [branch] if (u_postFx.z > 1.5)
            {
                d = axis * u_blurOffsets.z;
                fast += (texture2D(s_cur, v_texcoord0 + d).rgb + texture2D(s_cur, v_texcoord0 - d).rgb) * u_blurWeights.z;
            }
            [branch] if (u_postFx.z > 2.5)
            {
                d = axis * u_blurOffsets.w;
                fast += (texture2D(s_cur, v_texcoord0 + d).rgb + texture2D(s_cur, v_texcoord0 - d).rgb) * u_blurWeights.w;
            }
            gl_FragColor = vec4(applyModColor(fast, v_texcoord0), 1.0);
            return;
        }
        vec2 step = axis * u_post.z * 0.25;
        vec3 sum = texture2D(s_cur, v_texcoord0).rgb * 0.2270270270;
        sum += (texture2D(s_cur, v_texcoord0 + step).rgb + texture2D(s_cur, v_texcoord0 - step).rgb) * 0.1945945946;
        sum += (texture2D(s_cur, v_texcoord0 + step * 2.0).rgb + texture2D(s_cur, v_texcoord0 - step * 2.0).rgb) * 0.1216216216;
        sum += (texture2D(s_cur, v_texcoord0 + step * 3.0).rgb + texture2D(s_cur, v_texcoord0 - step * 3.0).rgb) * 0.0540540541;
        sum += (texture2D(s_cur, v_texcoord0 + step * 4.0).rgb + texture2D(s_cur, v_texcoord0 - step * 4.0).rgb) * 0.0162162162;
        gl_FragColor = vec4(applyModColor(sum,v_texcoord0), 1.0);
        return;
    }
    vec2 uv = v_texcoord0;
    [branch] if (u_postFx.x > 0.0)
    {
        float t = u_postFx.y;
        vec2 wobble = vec2(sin(uv.y * 23.0 + t * 1.9) + 0.6 * sin(uv.y * 41.0 - t * 2.7 + uv.x * 9.0),
                           cos(uv.x * 19.0 + t * 1.6) + 0.6 * cos(uv.x * 37.0 + t * 2.3 - uv.y * 7.0));
        vec2 edge = min(uv, vec2_splat(1.0) - uv);
        float fade = smoothstep(0.0, 0.04, min(edge.x, edge.y));
        uv += wobble * 0.0021 * u_postFx.x * fade;
    }
    vec3 color = texture2D(s_cur, uv).rgb;
    vec2 aaTexel = 1.0 / max(u_aaSize.xy, vec2_splat(1.0));
    [branch] if (u_aaSize.z > 0.5)
    {
        // u_aaSize.zw is the world depth size. Restricted to geometry edges,
        // a lower contrast threshold and the full subpixel blend are safe.
        [branch] if (u_postFx.w > 0.5)
        {
            [branch] if (perlinGeometryEdge(uv, 1.0 / u_aaSize.zw))
                color = perlinEdgeAATuned(uv, aaTexel, color, u_postFx.w, 0.0312, 0.063, 0.75);
        }
    }
    else
    {
        color = perlinEdgeAA(uv, aaTexel, color, u_postFx.w);
    }
    [branch] if (u_post.x > 0.0)
        color = mix(color, texture2D(s_hist, uv).rgb, u_post.x);
    [branch] if (u_bloom.x > 0.0)
    {
        vec3 glow = texture2D(s_bloom, uv).rgb * u_bloom.x;
        color = vec3_splat(1.0) - (vec3_splat(1.0) - color) * (vec3_splat(1.0) - clamp(glow, 0.0, 1.0));
    }

    color += perlinPostDither(gl_FragCoord.xy);
    gl_FragColor = vec4(applyModColor(color,v_texcoord0), 1.0);
}
}

[shader("vertex")]
VsOut vsMain(VsIn input)
{
    vs_stage::a_position = input.a_position;
    vs_stage::stageMain();
    VsOut output;
    output.clipPosition = vs_stage::gl_Position;
    output.v_texcoord0 = vs_stage::v_texcoord0;
    return output;
}

[shader("fragment")]
float4 fsMain(FsIn input) : SV_Target
{
    fs_stage::gl_FragCoord = input.fragCoord;
    fs_stage::v_texcoord0 = input.v_texcoord0;
    fs_stage::stageMain();
    return fs_stage::gl_FragColor;
}
