#include "compat.slang"

UNIFORMS_BEGIN
    vec4 u_post;
    vec4 u_bloomParams;
    vec4 u_bloomTexel;
    vec4 u_bloomSource; // source size and reciprocal
    vec4 u_rays;
    vec4 u_raysColor;
UNIFORMS_END

SAMPLER2D(s_cur, 28, 29);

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

vec3 sampleSrc(vec2 uv)
{
    return texture2DLod(s_cur, uv, 0.0).rgb;
}

vec3 downsample(vec2 uv, vec2 t)
{
    vec3 a = sampleSrc(uv + t * vec2(-2.0, -2.0));
    vec3 b = sampleSrc(uv + t * vec2(0.0, -2.0));
    vec3 c = sampleSrc(uv + t * vec2(2.0, -2.0));
    vec3 d = sampleSrc(uv + t * vec2(-1.0, -1.0));
    vec3 e = sampleSrc(uv + t * vec2(1.0, -1.0));
    vec3 f = sampleSrc(uv + t * vec2(-2.0, 0.0));
    vec3 g = sampleSrc(uv);
    vec3 h = sampleSrc(uv + t * vec2(2.0, 0.0));
    vec3 i = sampleSrc(uv + t * vec2(-1.0, 1.0));
    vec3 j = sampleSrc(uv + t * vec2(1.0, 1.0));
    vec3 k = sampleSrc(uv + t * vec2(-2.0, 2.0));
    vec3 l = sampleSrc(uv + t * vec2(0.0, 2.0));
    vec3 m = sampleSrc(uv + t * vec2(2.0, 2.0));
    // Collect repeated coefficients before the multiply-adds.
    return (d + e + g + i + j) * 0.125 + (b + f + h + l) * 0.0625 +
           (a + c + k + m) * 0.03125;
}

vec3 upsample(vec2 uv, vec2 t)
{
    // When t is exactly the source texel size, expand the original 1:2:1
    // tent convolved with bilinear sampling into four texels per axis.
    // Pair adjacent texels into two bilinear taps per axis, even for a
    // fractional source position. Clamp addressing preserves edge weights.
    [branch] if (u_bloomTexel.w > 0.5 && u_bloomTexel.w < 1.5)
    {
        // Exact 2x output has only two fractional source phases (.25/.75).
        // Precompute their paired weights and offsets; no per-pixel division
        // by a varying coefficient is needed. Derive phase from UV rather
        // than native fragment origin so flipped targets behave identically.
        vec2 phase = step(vec2_splat(0.5), fract(uv / t - 0.5));
        vec2 a = 2.5 - phase;
        vec2 b = 1.5 + phase;
        vec2 lo = uv - t * (0.55 + phase * (11.0 / 30.0));
        vec2 hi = uv + t * (11.0 / 12.0 - phase * (11.0 / 30.0));
        return (sampleSrc(lo) * (a.x * a.y) + sampleSrc(vec2(hi.x, lo.y)) * (b.x * a.y) +
                sampleSrc(vec2(lo.x, hi.y)) * (a.x * b.y) + sampleSrc(hi) * (b.x * b.y)) / 16.0;
    }
    [branch] if (u_bloomTexel.w > 1.5)
    {
        // For an arbitrary fractional source phase and a step of at most
        // one source texel, expand the original tent into four weights on
        // each axis, then pair adjacent weights using bilinear sampling.
        vec2 center = uv * u_bloomSource.xy - 0.5;
        vec2 base = floor(center);
        vec2 f = center - base;
        vec2 a = min(t * u_bloomSource.xy, vec2_splat(1.0));
        vec2 left = f - a, right = f + a;
        vec2 w0 = max(-left, vec2_splat(0.0));
        vec2 w1 = 2.0 * (1.0-f) + (1.0-abs(left)) + max(1.0-right, vec2_splat(0.0));
        vec2 w2 = 2.0 * f + max(left, vec2_splat(0.0)) + (1.0-abs(right-1.0));
        vec2 w3 = max(right-1.0, vec2_splat(0.0));
        vec2 wa = w0+w1, wb = w2+w3;
        vec2 lo = (base - 0.5 + w1 / max(wa, vec2_splat(1.0e-8))) * u_bloomSource.zw;
        vec2 hi = (base + 1.5 + w3 / max(wb, vec2_splat(1.0e-8))) * u_bloomSource.zw;
        return (sampleSrc(lo) * (wa.x*wa.y) + sampleSrc(vec2(hi.x,lo.y)) * (wb.x*wa.y) +
                sampleSrc(vec2(lo.x,hi.y)) * (wa.x*wb.y) + sampleSrc(hi) * (wb.x*wb.y)) / 16.0;
    }
    vec3 s = sampleSrc(uv) * 4.0;
    s += (sampleSrc(uv + t * vec2(-1.0, 0.0)) + sampleSrc(uv + t * vec2(1.0, 0.0)) + sampleSrc(uv + t * vec2(0.0, -1.0)) +
          sampleSrc(uv + t * vec2(0.0, 1.0))) * 2.0;
    s += sampleSrc(uv + t * vec2(-1.0, -1.0)) + sampleSrc(uv + t * vec2(1.0, -1.0)) + sampleSrc(uv + t * vec2(-1.0, 1.0)) +
         sampleSrc(uv + t * vec2(1.0, 1.0));
    return s / 16.0;
}

void stageMain()
{
    vec2 t = u_bloomTexel.xy;
    vec3 color;
    if (u_bloomParams.x < 0.5)
    {
        color = downsample(v_texcoord0, t);
        float br = max(color.r, max(color.g, color.b));
        float knee = max(u_bloomParams.z, 1.0e-4);
        float delta = br - u_bloomParams.y;
        float softInput = delta + knee;
        [branch] if (softInput <= 0.0 && delta <= 0.0)
        {
            gl_FragColor = vec4(0.0, 0.0, 0.0, 1.0);
            return;
        }
        float soft = clamp(softInput, 0.0, 2.0 * knee);
        soft = soft * soft / (4.0 * knee);
        float contrib = max(soft, delta) / max(br, 1.0e-4);
        color *= contrib;
    }
    else if (u_bloomParams.x < 1.5)
    {
        color = downsample(v_texcoord0, t);
    }
    else if (u_bloomParams.x < 2.5)
    {
        color = upsample(v_texcoord0, t);
    }
    else
    {
        vec2 toSun = u_rays.xy - v_texcoord0;
        float aspect = u_bloomTexel.z;
        float reach = length(vec2(toSun.x * aspect, toSun.y));
        float dither = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
        vec2 stepUv = toSun * (0.92 / 16.0);
        vec2 uv = v_texcoord0 + stepUv * dither;
        vec3 sum = vec3_splat(0.0);
        float w = 1.0;
        // Fixed 16-tap geometric weight sum, calculated once using the
        // original float recurrence rather than in each fragment.
        const float invTotal = 0.03895216063;
        for (int i = 0; i < 16; i++)
        {
            vec3 s = sampleSrc(uv);
            sum += s * w;
            w *= 1.06;
            uv += stepUv;
        }
        float falloff = exp(-reach * u_rays.w);
        color = sum * invTotal * u_raysColor.rgb * u_rays.z * falloff;
    }
    gl_FragColor = vec4(color, 1.0);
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
