#include "compat.slang"

UNIFORMS_BEGIN
    vec4 u_post;
    vec4 u_gen;
    vec4 u_genSize;
    vec4 u_genJitter;
    mat4 u_genNextToCur;
    mat4 u_genCurToNext;
    vec4 u_genFlow; // reserved, valid field, search radius in pixels, tile size
    vec4 u_genHistory; // previous jitter, extrapolation phase, valid history
    mat4 u_genCurToPrev;
    mat4 u_genPrevToCur;
    mat4 u_genPrevToNext;
    mat4 u_genNextToPrev;
UNIFORMS_END

SAMPLER2D(s_depth, 34, 35);
SAMPLER2D(s_world, 36, 37);
SAMPLER2D(s_final, 38, 39);
SAMPLER2D(s_hist, 30, 31);
SAMPLER2D(s_cur, 28, 29); // low-resolution residual motion field
SAMPLER2D(s_sceneDepth, 10, 11);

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

bool inside(vec2 uv)
{
    vec2 pad = 0.5 / u_genSize.xy;
    return all(uv >= pad) && all(uv <= vec2_splat(1.0) - pad);
}

vec2 uvOf(vec2 ndc)
{
    return vec2(ndc.x * 0.5 + 0.5, 0.5 + u_gen.z * ndc.y * 0.5);
}

float rawDepth(vec2 uv)
{
    // The temporal resolve is unjittered; its source depth is not.
    vec2 pad = 0.5 / max(u_genSize.zw, vec2_splat(1.0));
    return texture2DLod(s_depth, clamp(uv + u_genJitter.xy, pad, vec2_splat(1.0) - pad), 0.0).x;
}

float previousDepth(vec2 uv)
{
    vec2 pad = 0.5 / max(u_genSize.zw, vec2_splat(1.0));
    return texture2DLod(s_sceneDepth, clamp(uv + u_genHistory.xy, pad, vec2_splat(1.0) - pad), 0.0).x;
}

float linearDepth(float d)
{
    float n = u_gen.x;
    float f = u_gen.y;
    return n * f / max(n + d * (f - n), 1.0e-6);
}

bool projectDepth(mat4 transform, vec2 uv, float depth, out vec2 mapped, out float mappedDepth)
{
    vec2 xy = vec2(uv.x * 2.0 - 1.0, (uv.y * 2.0 - 1.0) * u_gen.z);
    vec4 c = mul(transform, vec4(xy, depth, 1.0));
    mapped = uv;
    mappedDepth = depth;
    if (!(c.w > 1.0e-5))
        return false;
    float d = c.z / c.w;
    if (!(d >= -0.001 && d <= 1.001))
        return false;
    mapped = uvOf(c.xy / c.w);
    mappedDepth = d;
    return all(abs(mapped) < vec2_splat(4.0));
}

bool projectClip(mat4 transform, vec2 uv, float depth, out vec2 mapped)
{
    float ignored;
    return projectDepth(transform, uv, depth, mapped, ignored);
}

bool sameSurface(float a, float b)
{
    // Compare in reciprocal-depth space without two divisions per candidate.
    float n = u_gen.x, f = u_gen.y;
    float da = max(n + a * (f - n), 1.0e-6);
    float db = max(n + b * (f - n), 1.0e-6);
    float nf = n * f;
    return (a <= 1.0e-6) == (b <= 1.0e-6) &&
           nf * abs(da - db) <= max(0.12 * da * db, 0.10 * nf * min(da, db));
}

float colorError(vec3 a, vec3 b)
{
    vec3 d = abs(a - b);
    return dot(d, vec3(0.25, 0.5, 0.25));
}

#ifndef PERLIN_FRAMEGEN_MOTION
// Inverse-warp with a short forward consistency solve. Reject occlusion
// boundaries rather than stretching the nearest foreground across a hole.
bool traceSource(vec2 uv, float seed, bool history, out vec2 src, out float raw)
{
    raw = seed;
    bool initialOk;
    if (history) initialOk = projectClip(u_genNextToPrev, uv, seed, src);
    else initialOk = projectClip(u_genNextToCur, uv, seed, src);
    if (!initialOk || !inside(src))
        return false;
    for (int i = 0; i < 3; ++i)
    {
        raw = history ? previousDepth(src) : rawDepth(src);
        // With identical depth the inverse projection already solves the
        // forward consistency equation. Very common for the sky and flat walls.
        if (i == 0 && raw == seed) return true;
        vec2 mapped;
        bool projected;
        if (history) projected = projectClip(u_genPrevToNext, src, raw, mapped);
        else projected = projectClip(u_genCurToNext, src, raw, mapped);
        if (!projected)
            return false;
        vec2 err = uv - mapped;
        if (max(abs(err.x * u_genSize.x), abs(err.y * u_genSize.y)) <= 0.75)
            return true;
        src += err;
        if (!inside(src)) return false;
    }
    return false;
}

#endif

#ifdef PERLIN_FRAMEGEN_MOTION
// Camera-compensated block matching at a fraction of the output resolution.
// The field contains *residual* backward displacement in output pixels,
// not camera motion. Reject depth edges, repetitive patches and bad matches.
struct MotionPatch {
    vec3 center;
    vec3 right;
    vec3 down;
    vec2 pixel;
};

// Reject a discontinuous source once. Every candidate uses the exact same
// three current-frame samples, including the refinement passes.
bool sourcePatch(vec2 src, float raw, out MotionPatch patch)
{
    patch.pixel = 2.0 / u_genSize.xy;
    vec2 right = src + vec2(patch.pixel.x, 0.0);
    vec2 down = src + vec2(0.0, patch.pixel.y);
    patch.center = patch.right = patch.down = vec3_splat(0.0);
    if (!inside(right) || !inside(down)) return false;
    if (!sameSurface(raw, rawDepth(right)) || !sameSurface(raw, rawDepth(down))) return false;
    patch.center = texture2DLod(s_world, src, 0.0).rgb;
    patch.right = texture2DLod(s_world, right, 0.0).rgb;
    patch.down = texture2DLod(s_world, down, 0.0).rgb;
    return true;
}

float patchCost(MotionPatch patch, vec2 prior, float expectedDepth)
{
    if (!inside(prior)) return 2.0;
    if (!sameSurface(expectedDepth, previousDepth(prior))) return 2.0;
    float cost = colorError(patch.center, texture2DLod(s_hist, prior, 0.0).rgb);
    if (cost > 0.18) return 2.0;
    vec2 right = prior + vec2(patch.pixel.x, 0.0);
    vec2 down = prior + vec2(0.0, patch.pixel.y);
    if (!inside(right) || !inside(down)) return 2.0;
    if (!sameSurface(expectedDepth, previousDepth(right)) ||
        !sameSurface(expectedDepth, previousDepth(down))) return 2.0;
    cost += colorError(patch.right, texture2DLod(s_hist, right, 0.0).rgb);
    cost += colorError(patch.down, texture2DLod(s_hist, down, 0.0).rgb);
    return cost / 3.0;
}

vec2 searchDirection(int i)
{
    return i < 4 ? vec2(i == 0 ? 1.0 : i == 1 ? -1.0 : 0.0,
                       i == 2 ? 1.0 : i == 3 ? -1.0 : 0.0)
                 : vec2(i == 4 || i == 6 ? 1.0 : -1.0, i < 6 ? 1.0 : -1.0);
}

vec4 estimateMotion(vec2 src)
{
    const vec4 invalid = vec4(0.5, 0.5, 0.0, 1.0);
    float raw = rawDepth(src);
    if (raw <= 1.0e-6 || linearDepth(raw) < (u_gen.w > 0.5 ? 0.30 : 0.20)) return invalid;
    vec2 predicted;
    float expectedDepth;
    if (!projectDepth(u_genCurToPrev, src, raw, predicted, expectedDepth) || !inside(predicted)) return invalid;
    MotionPatch reference;
    if (!sourcePatch(src, raw, reference)) return invalid;
    float initial = patchCost(reference, predicted, expectedDepth);
    // The full-resolution resolve handles camera-consistent pixels directly.
    if (initial < 0.045) return invalid;
    vec2 winner = vec2_splat(0.0);
    float best = initial, second = 2.0;
    // A bounded coarse search followed by three local refinements. The expensive
    // work runs once per 4x4 (or 8x8 on UMA) tile, not per synthesized pixel.
    int coarseCount = u_genFlow.z <= 8.0 ? 16 : 24;
    for (int i = 0; i < coarseCount; ++i) {
        float step = u_genFlow.z <= 8.0 ? (i < 8 ? 2.0 : 6.0)
            : i < 8 ? 4.0 : i < 16 ? u_genFlow.z * 0.5 : u_genFlow.z - 4.0;
        vec2 offset = searchDirection(i % 8) * step;
        float cost = patchCost(reference, predicted + offset / u_genSize.xy, expectedDepth);
        if (cost < best) { second = best; best = cost; winner = offset; }
        else second = min(second, cost);
    }
    // Ambiguous matches at distant positions must not drive extrapolation.
    if (!(best < 0.14 && initial - best > 0.025 && second - best > 0.012)) return invalid;
    // A zero-cost match cannot improve. Keep the coarse uniqueness test.
    for (int pass = 0; pass < 3 && best > 0.0; ++pass) {
        vec2 center = winner;
        float step = pass == 0 ? 2.0 : pass == 1 ? 1.0 : 0.5;
        for (int i = 0; i < 8; ++i) {
            vec2 offset = center + searchDirection(i) * step;
            if (any(abs(offset) > vec2_splat(u_genFlow.z))) continue;
            float cost = patchCost(reference, predicted + offset / u_genSize.xy, expectedDepth);
            if (cost < best) { best = cost; winner = offset; }
        }
    }
    if (!(best < 0.035 && initial - best > 0.025)) return invalid;
    // All search offsets are multiples of half a pixel, within +/-24.
    // Encode them losslessly in RG8, including an exact zero on either axis.
    return vec4((winner * 2.0 + 128.0) / 255.0, 1.0, 1.0);
}

#else
bool matchHistory(vec2 src, float raw, vec2 residual, float threshold)
{
    vec2 prior;
    float expectedDepth;
    if (!projectDepth(u_genCurToPrev, src, raw, prior, expectedDepth)) return false;
    prior += residual;
    if (!inside(prior)) return false;
    if (!sameSurface(expectedDepth, previousDepth(prior))) return false;
    return colorError(texture2DLod(s_world, src, 0.0).rgb, texture2DLod(s_hist, prior, 0.0).rgb) <= threshold;
}

vec2 flowResidual(vec4 flow)
{
    return (round(flow.xy * 255.0) - 128.0) * 0.5 / u_genSize.xy;
}

bool refineMotion(vec2 src, float raw, out vec2 refined)
{
    refined = src;
    if (u_genFlow.y > 0.5) {
        vec4 flow = texture2DLod(s_cur, src, 0.0);
        if (flow.z > 0.5) {
            vec2 residual = flowResidual(flow);
            vec2 target;
            float originalNextDepth;
            if (projectDepth(u_genCurToNext, src, raw, target, originalNextDepth)) {
                vec2 candidate = src + residual * u_genHistory.z;
                // A source pixel must map back to the target with its own depth
                // and the estimated object motion, not just the camera warp.
                for (int i = 0; i < 2; ++i) {
                    if (!inside(candidate)) break;
                    float candidateRaw = rawDepth(candidate);
                    vec2 mapped;
                    float nextDepth;
                    if (!projectDepth(u_genCurToNext, candidate, candidateRaw, mapped, nextDepth)) break;
                    vec2 error = target - (mapped - residual * u_genHistory.z);
                    if (max(abs(error.x * u_genSize.x), abs(error.y * u_genSize.y)) > 0.75) {
                        candidate += error;
                        continue;
                    }
                    // Reversed Z: a different surface may enter this pixel only
                    // if it is clearly in front. Do not invent hidden background.
                    bool visible = sameSurface(originalNextDepth, nextDepth) ||
                        (nextDepth > originalNextDepth && linearDepth(nextDepth) < linearDepth(originalNextDepth) * 0.9);
                    vec4 local = texture2DLod(s_cur, candidate, 0.0);
                    vec2 disagreement = abs((flowResidual(local) - residual) * u_genSize.xy);
                    if (visible && local.z > 0.5 && max(disagreement.x, disagreement.y) <= 2.0 &&
                        matchHistory(candidate, candidateRaw, residual, u_gen.w > 0.5 ? 0.035 : 0.055)) {
                        refined = candidate;
                        return true;
                    }
                    break;
                }
            }
        }
    }
    // In a stationary or camera-only region, the geometrical prediction is
    // preferable to a weak motion guess. Never synthesize a color-only blend.
    return matchHistory(src, raw, vec2_splat(0.0), u_gen.w > 0.5 ? 0.025 : 0.045);
}

bool recoverHistory(vec2 uv, float originalRaw, out vec3 recovered)
{
    recovered = vec3_splat(0.0);
    vec2 prior;
    float raw;
    if (u_genHistory.w < 0.5) return false;
    if (!traceSource(uv, originalRaw, true, prior, raw) ||
        max(abs(prior.x - uv.x), abs(prior.y - uv.y)) > 0.10) return false;
    // Use history only if it projects to a known, still-visible surface or
    // one that is currently hidden by closer geometry. Never reuse history
    // from an object that has vanished in front of the current surface.
    vec2 current;
    float expected;
    if (!projectDepth(u_genPrevToCur, prior, raw, current, expected) || !inside(current)) return false;
    float actual = rawDepth(current);
    vec3 color = texture2DLod(s_hist, prior, 0.0).rgb;
    if (sameSurface(expected, actual)) {
        if (colorError(color, texture2DLod(s_world, current, 0.0).rgb) > 0.035) return false;
    } else {
        // Reversed Z: greater depth is closer. Require a definite occluder.
        if (!(actual > expected && linearDepth(expected) > linearDepth(actual) * 1.15 &&
              linearDepth(expected) >= linearDepth(originalRaw))) return false;
        // Isolated history pixels at depth discontinuities are not reliable.
        vec2 pixelStep = 1.0 / u_genSize.xy;
        if (!sameSurface(raw, previousDepth(prior + vec2(pixelStep.x, 0.0))) ||
            !sameSurface(raw, previousDepth(prior + vec2(0.0, pixelStep.y)))) return false;
    }
    recovered = color;
    return true;
}

#endif

void stageMain()
{
    vec2 uv = v_texcoord0;
#ifdef PERLIN_FRAMEGEN_MOTION
    // Match texel centers. Even-sized tiles otherwise put all three taps on
    // nearest-filter boundaries and tiny projection errors change the winner.
    vec2 center = (floor(uv * u_genSize.xy) + vec2_splat(0.5)) / u_genSize.xy;
    gl_FragColor = estimateMotion(center);
#else
    vec3 shown = texture2DLod(s_final, uv, 0.0).rgb;
    vec3 world = texture2DLod(s_world, uv, 0.0).rgb;
    // Screen-space UI and hand remain exactly at their original positions.
    gl_FragColor = vec4(shown, 1.0);
    vec3 diff = abs(shown - world);
    if (max(diff.x, max(diff.y, diff.z)) > 0.002) return;
    float originalRaw = rawDepth(uv);
    if (linearDepth(originalRaw) < (u_gen.w > 0.5 ? 0.30 : 0.20)) return;
    // Pack composites and motion blur may contain screen-space shading that
    // has no corresponding world-space surface. Require matching history.
    if (u_gen.w > 0.5 && u_genHistory.w < 0.5) return;
    vec2 src;
    float raw;
    if (traceSource(uv, originalRaw, false, src, raw) &&
        max(abs(src.x - uv.x), abs(src.y - uv.y)) <= 0.10 && sameSurface(originalRaw, raw))
    {
        vec2 refined = src;
        if (u_genHistory.w > 0.5) {
            if (!refineMotion(src, raw, refined)) return;
        }
        gl_FragColor = vec4(texture2DLod(s_world, refined, 0.0).rgb, 1.0);
        return;
    }
    vec3 recovered;
    if (u_gen.w < 0.5 && recoverHistory(uv, originalRaw, recovered)) gl_FragColor = vec4(recovered, 1.0);
#endif
}
}

