#pragma once
// Edge-directed spatial AA. Quality 0 is a single original sample; higher
// levels widen the search along edges, never across the HUD or menus.
float perlinAALuma(float3 c) { return dot(c, float3(0.299, 0.587, 0.114)); }
float3 perlinEdgeAA(float2 uv, float2 texel, float3 center, float quality)
{
    [branch] if (quality < 0.5) return center;
    float nw = perlinAALuma(texture2DLod(s_cur, uv + texel * float2(-1.0, -1.0), 0.0).rgb);
    float ne = perlinAALuma(texture2DLod(s_cur, uv + texel * float2( 1.0, -1.0), 0.0).rgb);
    float sw = perlinAALuma(texture2DLod(s_cur, uv + texel * float2(-1.0,  1.0), 0.0).rgb);
    float se = perlinAALuma(texture2DLod(s_cur, uv + texel * float2( 1.0,  1.0), 0.0).rgb);
    float m = perlinAALuma(center);
    float lo = min(m, min(min(nw, ne), min(sw, se)));
    float hi = max(m, max(max(nw, ne), max(sw, se)));
    [branch] if (hi - lo < max(0.035, hi * 0.125)) return center;
    float2 dir = float2(-(nw + ne - sw - se), nw + sw - ne - se);
    float reduce = max((nw + ne + sw + se) * 0.03125, 0.0078125);
    dir = clamp(dir / (min(abs(dir.x), abs(dir.y)) + reduce), float2(-8.0, -8.0), float2(8.0, 8.0)) * texel;
    float3 a = 0.5 * (texture2DLod(s_cur, uv - dir / 6.0, 0.0).rgb +
                      texture2DLod(s_cur, uv + dir / 6.0, 0.0).rgb);
    [branch] if (quality < 1.5) return lerp(center, a, 0.65);
    float3 b = a * 0.5 + 0.25 * (texture2DLod(s_cur, uv - dir * 0.5, 0.0).rgb +
                                 texture2DLod(s_cur, uv + dir * 0.5, 0.0).rgb);
    float l = perlinAALuma(b);
    if (l < lo || l > hi) b = a;
    [branch] if (quality < 3.0) return b;
    float3 c = b * 0.75 + 0.125 * (texture2DLod(s_cur, uv - dir * 0.75, 0.0).rgb +
                                    texture2DLod(s_cur, uv + dir * 0.75, 0.0).rgb);
    l = perlinAALuma(c);
    return l < lo || l > hi ? b : c;
}
