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

float reduceSource(uint x, uint y)
{
    uint x1 = min(x + 1u, push.srcWidth - 1u);
    uint y1 = min(y + 1u, push.srcHeight - 1u);
    // Valid destination lanes always start within the source extent.
    // Select the source once and reuse row addresses for the four samples.
    if (push.fromDepth != 0u)
        return min(min(depthTex.Load(int3(int(x), int(y), 0)),
                       depthTex.Load(int3(int(x1), int(y), 0))),
                   min(depthTex.Load(int3(int(x), int(y1), 0)),
                       depthTex.Load(int3(int(x1), int(y1), 0))));
    uint row0 = push.srcOffset + y * push.srcWidth;
    uint row1 = push.srcOffset + y1 * push.srcWidth;
    return min(min(hiz[row0 + x], hiz[row0 + x1]), min(hiz[row1 + x], hiz[row1 + x1]));
}

[numthreads(8, 8, 1)]
void csMain(uint3 id : SV_DispatchThreadID, uint3 local : SV_GroupThreadID)
{
    bool valid = id.x < push.dstWidth && id.y < push.dstHeight;
    if (push.outputLevels <= 1u && !valid)
        return;
    // For normalized depth the identity for minimum is 1. Padding with
    // it instead of reloading the last texel gives the same valid mip values.
    // Every lane still reaches all shared-memory barriers.
    float d = 1.0f;
    if (valid)
    {
        d = reduceSource(id.x * 2u, id.y * 2u);
        hiz[push.dstOffsets.x + id.y * push.dstWidth + id.x] = d;
    }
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
