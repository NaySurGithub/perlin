
struct SectionRecord
{
    float minX;
    float minY;
    float minZ;
    uint first;
    float maxX;
    float maxY;
    float maxZ;
    uint bucket;
    uint faces[7];
    uint flags;
    int chunkX;
    int chunkZ;
    uint caveSlot;
    uint caveBit;
};

struct ChunkRow
{
    uint start;
    uint count;
    int chunkX;
    int chunkZ;
    float minX;
    float minY;
    float minZ;
    uint flags;
    float maxX;
    float maxY;
    float maxZ;
    uint pad;
};

struct CullParams
{
    float4 planes[6];
    float4 camera;
    float4 clipRow[4];
    uint recordCount;
    int cullRadius;
    int cameraChunkX;
    int cameraChunkZ;
    uint hizLevels;
    uint depthWidth;
    uint depthHeight;
    uint options;
    uint4 hizOffsets[4];
};

[[vk::binding(0, 0)]] StructuredBuffer<SectionRecord> records : register(t0, space0);
[[vk::binding(1, 0)]] StructuredBuffer<uint2> buckets : register(t1, space0);
[[vk::binding(2, 0)]] StructuredBuffer<uint> caveBits : register(t2, space0);
[[vk::binding(3, 0)]] RWStructuredBuffer<uint> visibility : register(u3, space0);
[[vk::binding(4, 0)]] RWStructuredBuffer<uint> commandsEarly : register(u4, space0);
[[vk::binding(5, 0)]] RWStructuredBuffer<uint> commandsLate : register(u5, space0);
[[vk::binding(6, 0)]] RWStructuredBuffer<Atomic<uint>> counts : register(u6, space0);
[[vk::binding(7, 0)]] RWStructuredBuffer<uint> hiz : register(u7, space0);
[[vk::binding(8, 0)]] ConstantBuffer<CullParams> params : register(b8, space0);
[[vk::binding(9, 0)]] StructuredBuffer<ChunkRow> chunkTable : register(t9, space0);
[[vk::binding(10, 0)]] RWStructuredBuffer<uint> commandsShadow : register(u10, space0);

struct PushData
{
    uint mode;
    uint bucketCount;
    uint hizValid;
    uint chunkCount;
    uint sliceFirst;
    uint sliceEnd;
    uint pad0;
    uint pad1;
    float4 shadowPlanes[6];
};
[[vk::push_constant]] ConstantBuffer<PushData> push : register(b0, space15);

static const uint kFlagLod = 1u;
static const uint kOptFaces = 1u;
static const uint kOptCave = 2u;
static const uint kOptHiz = 4u;
static const uint kOptLocalIndices = 8u;
static const uint kOptNearFirst = 16u;
static const uint kOptPackedHiz = 32u;
static const uint kLocalIndexCount = 98298u;

bool insideFrustum(SectionRecord r)
{
    for (uint i = 0; i < 6; i++)
    {
        float4 p = params.planes[i];
        float x = p.x >= 0.0f ? r.maxX : r.minX;
        float y = p.y >= 0.0f ? r.maxY : r.minY;
        float z = p.z >= 0.0f ? r.maxZ : r.minZ;
        if (p.x * x + p.y * y + p.z * z + p.w < 0.0f)
            return false;
    }
    return true;
}

bool survivesCave(SectionRecord r)
{
    uint bit = r.caveBit & 255u;
    if ((params.options & kOptCave) != 0u && r.caveSlot != 0xFFFFFFFFu && bit < 32u)
    {
        if ((caveBits[r.caveSlot] & (1u << bit)) == 0u)
            return false;
    }
    return true;
}

bool survivesCoarse(SectionRecord r)
{
    if (r.bucket == 0xFFFFFFFFu)
        return false;
    if ((r.flags & kFlagLod) == 0u && params.cullRadius > 0)
    {
        int dx = r.chunkX - params.cameraChunkX;
        int dz = r.chunkZ - params.cameraChunkZ;
        // Same rounded footprint as ChunkTrackingView.isInViewDistance in Java 26.3.
        int reach = params.cullRadius;
        dx = max(0, abs(dx) - 1);
        dz = max(0, abs(dz) - 1);
        if (dx >= reach || dz >= reach || dx * dx + dz * dz >= reach * reach)
            return false;
    }
    return survivesCave(r) && insideFrustum(r);
}

float4 toClip(float3 p)
{
    float4 v = float4(p, 1.0f);
    return float4(dot(params.clipRow[0], v), dot(params.clipRow[1], v), dot(params.clipRow[2], v),
                  dot(params.clipRow[3], v));
}

bool occluded(SectionRecord r)
{
    float3 c = params.camera.xyz;
    if (c.x >= r.minX && c.x <= r.maxX && c.y >= r.minY && c.y <= r.maxY && c.z >= r.minZ && c.z <= r.maxZ)
        return false;
    float2 lo = float2(1.0f, 1.0f);
    float2 hi = float2(0.0f, 0.0f);
    float nearest = 0.0f;
    for (uint i = 0; i < 8; i++)
    {
        float3 p = float3((i & 1u) != 0u ? r.maxX : r.minX, (i & 2u) != 0u ? r.maxY : r.minY,
                          (i & 4u) != 0u ? r.maxZ : r.minZ);
        float4 clip = toClip(p);
        if (clip.w <= 1e-3f)
            return false;
        float3 ndc = clip.xyz / clip.w;
        float2 uv = float2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f);
        lo = min(lo, uv);
        hi = max(hi, uv);
        nearest = max(nearest, ndc.z);
    }
    if (hi.x < 0.0f || hi.y < 0.0f || lo.x > 1.0f || lo.y > 1.0f)
        return false;
    lo = saturate(lo);
    hi = saturate(hi);
    float2 size = float2(float(params.depthWidth), float(params.depthHeight));
    int2 p0 = max(int2(lo * size) - 1, int2(0, 0));
    int2 p1 = min(int2(hi * size) + 1, int2(params.depthWidth, params.depthHeight) - 1);
    int extent = max(p1.x - p0.x, p1.y - p0.y) + 1;
    // Smallest mip whose footprint covers the rectangle, capped by the
    // actual pyramid. firstbithigh is defined for the positive argument.
    uint level = min(uint(firstbithigh(uint(max(extent - 1, 1)))), params.hizLevels - 1u);
    int shift = int(level) + 1;
    uint w = ((params.depthWidth - 1u) >> shift) + 1u;
    uint h = ((params.depthHeight - 1u) >> shift) + 1u;
    int x0 = min(p0.x >> shift, int(w) - 1);
    int y0 = min(p0.y >> shift, int(h) - 1);
    int x1 = min(p1.x >> shift, int(w) - 1);
    int y1 = min(p1.y >> shift, int(h) - 1);
    // The old min reduction read every sample, even if the first already
    // proved the box potentially visible. Preserve the strict reversed-Z
    // comparison and err on the visible side for non-finite depth values.
    if (!(nearest < 1.0f)) return false;
    uint base = params.hizOffsets[level >> 2][level & 3u];
    [branch] if ((params.options & kOptPackedHiz) != 0u)
    {
        uint stride = (w + 1u) >> 1u;
        // Packed depths are finite nonnegative floats, encoded by their
        // upper 16 bits. Their integer ordering is their depth ordering.
        // Test two adjacent samples with one word load where both are in
        // bounds; never test the unused high half of an odd-width row.
        for (int y = y0; y <= y1; ++y)
        {
            uint row = base + uint(y) * stride;
            for (int x = x0; x <= x1;)
            {
                uint word = hiz[row + (uint(x) >> 1u)];
                uint depth;
                if ((x & 1) == 0 && x < x1)
                {
                    depth = min(word & 0xFFFFu, word >> 16u);
                    x += 2;
                }
                else
                {
                    depth = (word >> ((uint(x) & 1u) * 16u)) & 0xFFFFu;
                    ++x;
                }
                if (!(nearest < asfloat(depth << 16u))) return false;
            }
        }
    }
    else
    {
        for (int y = y0; y <= y1; ++y)
        {
            uint row = base + uint(y) * w;
            for (int x = x0; x <= x1; ++x)
                if (!(nearest < asfloat(hiz[row + uint(x)]))) return false;
        }
    }
    return true;
}

uint visibleFaces(SectionRecord r)
{
    if ((params.options & kOptFaces) == 0u)
        return 0x7Fu;
    float3 c = params.camera.xyz;
    float m = params.camera.w;
    uint mask = 1u << 3;
    if (c.x > r.minX - m)
        mask |= 1u << 0;
    if (c.y > r.minY - m)
        mask |= 1u << 1;
    if (c.z > r.minZ - m)
        mask |= 1u << 2;
    if (c.z < r.maxZ + m)
        mask |= 1u << 4;
    if (c.y < r.maxY + m)
        mask |= 1u << 5;
    if (c.x < r.maxX + m)
        mask |= 1u << 6;
    return mask;
}

// Keep the common one-range case out of the dynamically indexed local
// run arrays. Capacity and split rules are identical to the general path.
void writeRange(uint first, uint remaining, bool local, bool late, uint base, inout uint slot)
{
    do
    {
        uint count = local ? min(remaining, kLocalIndexCount) : remaining;
        uint at = (base + slot++) * 5u;
        uint firstIndex = local ? 0u : first;
        uint vertexBase = local ? (first / 6u) * 4u : 0u;
        if (late)
        {
            commandsLate[at + 0] = count;
            commandsLate[at + 1] = 1u;
            commandsLate[at + 2] = firstIndex;
            commandsLate[at + 3] = vertexBase;
            commandsLate[at + 4] = 0u;
        }
        else
        {
            commandsEarly[at + 0] = count;
            commandsEarly[at + 1] = 1u;
            commandsEarly[at + 2] = firstIndex;
            commandsEarly[at + 3] = vertexBase;
            commandsEarly[at + 4] = 0u;
        }
        first += count;
        remaining -= count;
    } while (remaining != 0u);
}

void emit(SectionRecord r, bool late)
{
    uint total = r.flags >> 8u;
    uint occupied = (r.flags >> 1u) & 0x7Fu;
    // The always-visible "other" group covers unsplit geometry, e.g.
    // foliage, cutout and some models. No camera face tests are needed.
    uint mask = total != 0u && occupied == 8u ? 0x7Fu : visibleFaces(r);
    bool local = (params.options & kOptLocalIndices) != 0u;
    uint first = r.first;
    uint singleCount = 0u;
    if (total != 0u)
    {
        uint visible = occupied & mask;
        if (visible == 0u) return;
        if (visible == occupied) singleCount = total;
        else
        {
            uint low = uint(firstbitlow(visible));
            uint high = uint(firstbithigh(visible));
            uint middle = ((2u << high) - 1u) & ~((1u << low) - 1u);
            uint hidden = occupied & ~visible;
            if ((middle & hidden) == 0u)
            {
                // All hidden, nonempty groups lie before or after the
                // visible interval. Only read those groups' index counts.
                singleCount = total;
                while (hidden != 0u)
                {
                    uint g = uint(firstbitlow(hidden));
                    uint n = r.faces[g];
                    if (g < low) first += n;
                    singleCount -= n;
                    hidden &= hidden - 1u;
                }
            }
        }
    }
    uint2 b = buckets[r.bucket];
    bool isNear = false;
    if ((params.options & kOptNearFirst) != 0u && (r.bucket % 3u) == 0u && !late)
    {
        float3 camera = params.camera.xyz;
        float3 delta = max(max(float3(r.minX, r.minY, r.minZ) - camera,
                               camera - float3(r.maxX, r.maxY, r.maxZ)), float3(0.0, 0.0, 0.0));
        isNear = dot(delta, delta) <= 1600.0f;
    }
    uint base = b.x + (isNear ? push.pad0 : 0u);
    uint counter = (isNear ? 3u * push.bucketCount : late ? push.bucketCount : 0u) + r.bucket;
    [branch] if (singleCount != 0u)
    {
        uint needed = local ? (singleCount + kLocalIndexCount - 1u) / kLocalIndexCount : 1u;
        uint slot = counts[counter].add(needed);
        if (slot + needed <= b.y) writeRange(first, singleCount, local, late, base, slot);
        return;
    }
    uint runFirst[4] = { 0u, 0u, 0u, 0u };
    uint runCount[4] = { 0u, 0u, 0u, 0u };
    uint runs = 0;
    uint offset = r.first;
    bool open = false;
    for (uint g = 0; g < 7; g++)
    {
        uint n = r.faces[g];
        if (n != 0u && (mask & (1u << g)) != 0u)
        {
            if (open) runCount[runs - 1] += n;
            else if (runs < 4)
            {
                runFirst[runs] = offset;
                runCount[runs] = n;
                runs++;
                open = true;
            }
        }
        else if (n != 0u) open = false;
        offset += n;
    }
    if (runs == 0u) return;
    uint needed = runs;
    if (local)
    {
        needed = 0u;
        for (uint i = 0; i < runs; i++)
            needed += (runCount[i] + kLocalIndexCount - 1u) / kLocalIndexCount;
    }
    uint slot = counts[counter].add(needed);
    if (slot + needed > b.y) return;
    for (uint i = 0; i < runs; i++)
        writeRange(runFirst[i], runCount[i], local, late, base, slot);
}

bool insideShadow(SectionRecord r)
{
    for (uint i = 0; i < 6; i++)
    {
        float4 p = push.shadowPlanes[i];
        float x = p.x >= 0.0f ? r.maxX : r.minX;
        float y = p.y >= 0.0f ? r.maxY : r.minY;
        float z = p.z >= 0.0f ? r.maxZ : r.minZ;
        if (p.x * x + p.y * y + p.z * z + p.w < 0.0f)
            return false;
    }
    return true;
}

void emitShadow(SectionRecord r)
{
    uint total = r.flags >> 8u;
    if (total == 0u)
        for (uint g = 0; g < 7; g++)
            total += r.faces[g];
    if (total == 0u)
        return;
    bool local = (params.options & kOptLocalIndices) != 0u;
    uint needed = local ? (total + kLocalIndexCount - 1u) / kLocalIndexCount : 1u;
    uint2 b = buckets[r.bucket];
    uint slot = counts[push.bucketCount * 2u + r.bucket].add(needed);
    if (slot + needed > b.y)
        return;
    uint first = r.first;
    do
    {
        uint count = local ? min(total, kLocalIndexCount) : total;
        uint at = (b.x + slot++) * 5u;
        commandsShadow[at + 0] = count;
        commandsShadow[at + 1] = 1u;
        commandsShadow[at + 2] = local ? 0u : first;
        commandsShadow[at + 3] = local ? (first / 6u) * 4u : 0u;
        commandsShadow[at + 4] = 0u;
        total -= count;
        first += count;
    } while (total != 0u);
}

#ifndef PERLIN_TERRAIN_CPU_REFERENCE
// One 64-lane group processes eight chunk rows. The first lane of each
// eight-lane partition loads the row and classifies its bounding volume.
// Empty ranges and record-arena holes are never scanned. This also works
// without wave/subgroup instructions or vendor-specific wave widths.
groupshared uint rowStart[8];
groupshared uint rowCount[8];
groupshared uint rowClass[8];
groupshared uint rowCave[8];
static const uint kOutside = 0x80000000u;
static const uint kRowSharedLayers = 2u;
static const uint kSharedClass = 0x100u;

// A zero plane mask means entirely inside; only planes intersecting the
// parent box need to be tested against its individual section bounds.
uint classifyChunk(ChunkRow r, bool shadow)
{
    if (!shadow && (r.flags & kFlagLod) == 0u && params.cullRadius > 0)
    {
        int dx = max(0, abs(r.chunkX - params.cameraChunkX) - 1);
        int dz = max(0, abs(r.chunkZ - params.cameraChunkZ) - 1);
        int reach = params.cullRadius;
        if (dx >= reach || dz >= reach || dx * dx + dz * dz >= reach * reach) return kOutside;
    }
    uint planeMask = 0u;
    for (uint i = 0u; i < 6u; ++i)
    {
        float4 p = shadow ? push.shadowPlanes[i] : params.planes[i];
        float x = p.x >= 0.0f ? r.maxX : r.minX;
        float y = p.y >= 0.0f ? r.maxY : r.minY;
        float z = p.z >= 0.0f ? r.maxZ : r.minZ;
        float distance = p.x * x + p.y * y + p.z * z + p.w;
        // Bound rounding error for every possible child corner, including
        // large coordinates or a chunk crossing zero on an axis.
        float margin = 0.000001f * (abs(p.x) * max(abs(r.minX), abs(r.maxX)) +
                                    abs(p.y) * max(abs(r.minY), abs(r.maxY)) +
                                    abs(p.z) * max(abs(r.minZ), abs(r.maxZ)) + abs(p.w) + 1.0f);
        if (distance < -margin) return kOutside;
        x = p.x >= 0.0f ? r.minX : r.maxX;
        y = p.y >= 0.0f ? r.minY : r.maxY;
        z = p.z >= 0.0f ? r.minZ : r.maxZ;
        distance = p.x * x + p.y * y + p.z * z + p.w;
        if (!(distance >= margin)) planeMask |= 1u << i;
    }
    return planeMask;
}

bool insidePlanes(SectionRecord r, uint mask, bool shadow)
{
    while (mask != 0u)
    {
        uint i = uint(firstbitlow(mask));
        mask &= mask - 1u;
        float4 p = shadow ? push.shadowPlanes[i] : params.planes[i];
        float x = p.x >= 0.0f ? r.maxX : r.minX;
        float y = p.y >= 0.0f ? r.maxY : r.minY;
        float z = p.z >= 0.0f ? r.maxZ : r.minZ;
        if (p.x * x + p.y * y + p.z * z + p.w < 0.0f) return false;
    }
    return true;
}

void groupedCull(uint groupId, uint local)
{
    uint part = local >> 3u;
    uint lane = local & 7u;
    bool shadow = push.mode == 7u;
    uint row = groupId * 8u + part + (shadow ? push.pad1 : 0u);
    if (lane == 0u)
    {
        rowStart[part] = 0u;
        rowCount[part] = 0u;
        rowClass[part] = kOutside;
        rowCave[part] = 0xFFFFFFFFu;
        if (row < push.chunkCount)
        {
            ChunkRow chunk = chunkTable[row];
            uint first = chunk.start;
            uint end = chunk.start + chunk.count;
            if (shadow)
            {
                first = max(first, push.sliceFirst);
                end = min(end, push.sliceEnd);
            }
            rowStart[part] = first;
            rowCount[part] = end > first ? end - first : 0u;
            uint classification = push.mode == 6u ? 0u : classifyChunk(chunk, shadow);
            rowClass[part] = classification;
            if (!shadow && classification != kOutside && (chunk.flags & kRowSharedLayers) != 0u)
                rowClass[part] |= kSharedClass;
            if (!shadow && push.mode != 6u && classification != kOutside &&
                (params.options & kOptCave) != 0u && chunk.pad != 0xFFFFFFFFu)
                rowCave[part] = caveBits[chunk.pad];
        }
    }
    GroupMemoryBarrierWithGroupSync();
    uint classification = rowClass[part];
    bool sharedLayers = (classification & kSharedClass) != 0u;
    classification &= ~kSharedClass;
    if ((push.mode == 4u || shadow) && classification == kOutside) return;
    uint cave = rowCave[part];
    for (uint offset = lane; offset < rowCount[part]; offset += 8u)
    {
        uint i = rowStart[part] + offset;
        if (i >= params.recordCount) continue;
        if (shadow)
        {
            SectionRecord r = records[i];
            if (r.bucket != 0xFFFFFFFFu && insidePlanes(r, classification, true)) emitShadow(r);
            continue;
        }
        if (classification == kOutside)
        {
            // Clear all record histories in rejected chunks. The layer
            // grouping is irrelevant here; each lane owns its word.
            if (push.mode == 5u) visibility[i] = 0u;
            continue;
        }
        // All layer records of one section have identical spatial bounds
        // and cave membership. Only the group head may read/write their
        // visibility words. Continuations do not race those accesses.
        uint layerCount = 1u;
        [branch] if (sharedLayers)
        {
            layerCount = records[i].caveBit >> 8u;
            if (layerCount == 0u) continue;
        }
        if (push.mode == 6u)
        {
            // The grouped early pass gives all layers the same candidate
            // bit, but their previous visibility bits remain independent.
            uint candidate = visibility[i];
            if ((candidate & 2u) == 0u) continue;
            SectionRecord r = records[i];
            bool seen = (params.options & kOptHiz) == 0u || push.hizValid == 0u || !occluded(r);
            for (uint layer = 0u; layer < layerCount; ++layer)
            {
                uint at = i + layer;
                uint old = layer == 0u ? candidate : visibility[at];
                visibility[at] = seen ? 1u : 0u;
                if (seen && (old & 1u) == 0u)
                {
                    SectionRecord item = r;
                    if (layer != 0u) item = records[at];
                    emit(item, true);
                }
            }
            continue;
        }
        SectionRecord r = records[i];
        uint bit = r.caveBit & 255u;
        bool caveVisible = bit >= 32u || (cave & (1u << (bit & 31u))) != 0u;
        bool alive = r.bucket != 0xFFFFFFFFu && caveVisible && insidePlanes(r, classification, false);
        for (uint layer = 0u; layer < layerCount; ++layer)
        {
            uint at = i + layer;
            if (push.mode == 4u)
            {
                if (alive)
                {
                    SectionRecord item = r;
                    if (layer != 0u) item = records[at];
                    emit(item, false);
                }
            }
            else
            {
                uint was = visibility[at] & 1u;
                visibility[at] = alive ? (was | 2u) : 0u;
                if (alive && was != 0u)
                {
                    SectionRecord item = r;
                    if (layer != 0u) item = records[at];
                    emit(item, false);
                }
            }
        }
    }
}

#endif
[numthreads(64, 1, 1)]
void csMain(uint3 id : SV_DispatchThreadID
#ifndef PERLIN_TERRAIN_CPU_REFERENCE
            , uint3 groupId : SV_GroupID, uint local : SV_GroupIndex
#endif
            )
{
#ifndef PERLIN_TERRAIN_CPU_REFERENCE
    // Uniform across the dispatch, so every lane reaches the group barrier.
    if (push.mode >= 4u)
    {
        groupedCull(groupId.x, local);
        return;
    }
#endif
    uint i = id.x;
    if (push.mode == 3u)
    {
        i += push.sliceFirst;
        if (i >= push.sliceEnd || i >= params.recordCount)
            return;
        SectionRecord sr = records[i];
        if (sr.bucket != 0xFFFFFFFFu && insideShadow(sr))
            emitShadow(sr);
        return;
    }
    if (i >= params.recordCount)
        return;
    // The regular early pass already did the radius, cave and frustum
    // tests. Bit 0 is previous visibility; bit 1 marks this frame's coarse
    // candidate. Rejected records need not load SectionRecord at all here.
    if (push.mode == 2u && push.pad1 != 0u)
    {
        uint candidate = visibility[i];
        if ((candidate & 2u) == 0u) return;
        SectionRecord r = records[i];
        bool seen = (params.options & kOptHiz) == 0u || push.hizValid == 0u || !occluded(r);
        visibility[i] = seen ? 1u : 0u;
        if (seen && (candidate & 1u) == 0u) emit(r, true);
        return;
    }
    SectionRecord r = records[i];
    bool alive = survivesCoarse(r);
    if (push.mode == 0u)
    {
        if (alive) emit(r, false);
        return;
    }
    if (push.mode == 1u)
    {
        uint was = visibility[i] & 1u;
        // Dead records are reset here rather than in the late pass.
        visibility[i] = alive ? (was | 2u) : 0u;
        if (alive && was != 0u) emit(r, false);
        return;
    }
    // Work-graph fallback uses its original coarse test.
    if (!alive)
    {
        visibility[i] = 0u;
        return;
    }
    bool seen = (params.options & kOptHiz) == 0u || push.hizValid == 0u || !occluded(r);
    uint was = visibility[i] & 1u;
    visibility[i] = seen ? 1u : 0u;
    if (seen && was == 0u) emit(r, true);
}
