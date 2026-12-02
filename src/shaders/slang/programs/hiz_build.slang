[[vk::binding(0, 0)]] Texture2D<float> depthTex : register(t0, space0);
[[vk::binding(1, 0)]] RWStructuredBuffer<uint> hiz : register(u1, space0);

struct PushData
{
    uint srcWidth;
    uint srcHeight;
    uint dstWidth;
    uint dstHeight;
    uint srcOffset;
    uint fromDepth;
    uint outputLevels;
    uint pad;
    uint4 dstOffsets;
};
[[vk::push_constant]] ConstantBuffer<PushData> push : register(b0, space15);

groupshared float tile[64];

float source(uint x, uint y)
{
    if (push.fromDepth != 0u)
        return depthTex.Load(int3(int(x), int(y), 0));
    return asfloat(hiz[push.srcOffset + y * push.srcWidth + x]);
}

// Two conservative 16-bit depths per word. For nonnegative IEEE floats,
// dropping the low mantissa bits is monotonic and rounds toward zero. A
// reversed-Z occlusion comparison can consequently reject fewer boxes but
// never more than the original full-precision minimum pyramid.
groupshared uint packedTile[64];
uint lowerDepth(float d)
{
    return d > 0.0f ? (asuint(min(d, 1.0f)) >> 16u) : 0u;
}
uint minWord(uint a)
{
    return min(a & 0xFFFFu, a >> 16u);
}
uint packedMin(uint a, uint b)
{
    return min(minWord(a), minWord(b));
}
uint reducedDepth(uint x, uint y)
{
    uint sx = x * 2u, sy = y * 2u;
    uint y1 = min(sy + 1u, push.srcHeight - 1u);
    if (push.fromDepth != 0u)
    {
        uint x1 = min(sx + 1u, push.srcWidth - 1u);
        // Encode each input before the min, including any non-finite input.
        return min(min(lowerDepth(depthTex.Load(int3(int(sx), int(sy), 0))),
                       lowerDepth(depthTex.Load(int3(int(x1), int(sy), 0)))),
                   min(lowerDepth(depthTex.Load(int3(int(sx), int(y1), 0))),
                       lowerDepth(depthTex.Load(int3(int(x1), int(y1), 0)))));
    }
    uint row = (push.srcWidth + 1u) >> 1u;
    uint at = push.srcOffset + (sx >> 1u);
    return packedMin(hiz[at + sy * row], hiz[at + y1 * row]);
}
void buildPacked(uint3 id, uint3 local)
{
    // Each lane owns one complete word (two horizontally adjacent outputs).
    // The final odd texel is duplicated into the unused half, avoiding races.
    uint w = (push.dstWidth + 1u) >> 1u;
    uint x = min(id.x * 2u, push.dstWidth - 1u);
    uint y = min(id.y, push.dstHeight - 1u);
    uint a = reducedDepth(x, y);
    uint b = reducedDepth(min(x + 1u, push.dstWidth - 1u), y);
    uint word = a | (b << 16u);
    if (id.x < w && id.y < push.dstHeight)
        hiz[push.dstOffsets.x + id.y * w + id.x] = word;
    if (push.outputLevels <= 1u) return;
    uint at = local.y * 8u + local.x;
    packedTile[at] = word;
    GroupMemoryBarrierWithGroupSync();
    for (uint level = 1u; level < push.outputLevels; ++level)
    {
        uint stride = 1u << (level - 1u);
        uint mask = (stride << 1u) - 1u;
        if ((local.x & mask) == 0u && (local.y & mask) == 0u)
        {
            a = packedMin(packedTile[at], packedTile[at + 8u * stride]);
            b = packedMin(packedTile[at + stride], packedTile[at + 9u * stride]);
            uint2 pos = id.xy >> level;
            uint nextW = ((push.dstWidth - 1u) >> level) + 1u;
            uint nextH = ((push.dstHeight - 1u) >> level) + 1u;
            uint nextRow = (nextW + 1u) >> 1u;
            // On odd edges, duplicate the final logical texel in the high
            // half. Subsequent reductions read both halves of a word.
            if (pos.x * 2u + 1u >= nextW) b = a;
            word = a | (b << 16u);
            packedTile[at] = word;
            if (pos.x < nextRow && pos.y < nextH)
                hiz[push.dstOffsets[level] + pos.y * nextRow + pos.x] = word;
        }
        if (level + 1u < push.outputLevels) GroupMemoryBarrierWithGroupSync();
    }
}

[numthreads(8, 8, 1)]
void csMain(uint3 id : SV_DispatchThreadID, uint3 local : SV_GroupThreadID)
{
    if (push.pad != 0u)
    {
        buildPacked(id, local);
        return;
    }
    // All lanes participate in the barriers, including the partial edge tiles.
    // Clamp their source coordinates to replicate the edge exactly as the old
    // separate per-level dispatches did, including odd and one-pixel dimensions.
    uint x = min(id.x, push.dstWidth - 1u) * 2u;
    uint y = min(id.y, push.dstHeight - 1u) * 2u;
    uint x1 = min(x + 1u, push.srcWidth - 1u);
    uint y1 = min(y + 1u, push.srcHeight - 1u);
    float d = min(min(source(x, y), source(x1, y)), min(source(x, y1), source(x1, y1)));
    if (id.x < push.dstWidth && id.y < push.dstHeight)
        hiz[push.dstOffsets.x + id.y * push.dstWidth + id.x] = asuint(d);
    if (push.outputLevels <= 1u)
        return;
    uint at = local.y * 8u + local.x;
    tile[at] = d;
    GroupMemoryBarrierWithGroupSync();
    // The active lanes reduce disjoint 2x2 regions. Keep each result in the
    // top-left slot so no other active lane reads a location being overwritten.
    for (uint level = 1u; level < push.outputLevels; ++level)
    {
        uint stride = 1u << (level - 1u);
        uint mask = (stride << 1u) - 1u;
        if ((local.x & mask) == 0u && (local.y & mask) == 0u)
        {
            d = min(min(tile[at], tile[at + stride]), min(tile[at + 8u * stride], tile[at + 9u * stride]));
            tile[at] = d;
            uint2 pos = id.xy >> level;
            uint w = ((push.dstWidth - 1u) >> level) + 1u;
            uint h = ((push.dstHeight - 1u) >> level) + 1u;
            if (pos.x < w && pos.y < h)
                hiz[push.dstOffsets[level] + pos.y * w + pos.x] = asuint(d);
        }
        // The final level has no group-shared consumer.
        if (level + 1u < push.outputLevels) GroupMemoryBarrierWithGroupSync();
    }
}
