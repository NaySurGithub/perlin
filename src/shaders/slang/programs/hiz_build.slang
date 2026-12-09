[[vk::binding(0, 0)]] Texture2D<float> depthTex : register(t0, space0);
[[vk::binding(1, 0)]] RWStructuredBuffer<float> hiz : register(u1, space0);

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
    x = min(x, push.srcWidth - 1u);
    y = min(y, push.srcHeight - 1u);
    if (push.fromDepth != 0u)
        return depthTex.Load(int3(int(x), int(y), 0));
    return hiz[push.srcOffset + y * push.srcWidth + x];
}

[numthreads(8, 8, 1)]
void csMain(uint3 id : SV_DispatchThreadID, uint3 local : SV_GroupThreadID)
{
    // Single-level dispatches never share data or synchronize. Edge lanes
    // can skip redundant depth loads when no later mip needs them.
    if (push.outputLevels <= 1u && (id.x >= push.dstWidth || id.y >= push.dstHeight))
        return;
    // All lanes participate in multi-level barriers, including partial edge tiles.
    // Clamp their source coordinates to replicate the edge exactly as the old
    // separate per-level dispatches did, including odd and one-pixel dimensions.
    uint x = min(id.x, push.dstWidth - 1u) * 2u;
    uint y = min(id.y, push.dstHeight - 1u) * 2u;
    float d = min(min(source(x, y), source(x + 1u, y)), min(source(x, y + 1u), source(x + 1u, y + 1u)));
    if (id.x < push.dstWidth && id.y < push.dstHeight)
        hiz[push.dstOffsets.x + id.y * push.dstWidth + id.x] = d;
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
            if (level + 1u < push.outputLevels)
                tile[at] = d;
            uint2 pos = id.xy >> level;
            uint w = ((push.dstWidth - 1u) >> level) + 1u;
            uint h = ((push.dstHeight - 1u) >> level) + 1u;
            if (pos.x < w && pos.y < h)
                hiz[push.dstOffsets[level] + pos.y * w + pos.x] = d;
        }
        // No subsequent shared-memory reader after the final output.
        if (level + 1u < push.outputLevels)
            GroupMemoryBarrierWithGroupSync();
    }
}
