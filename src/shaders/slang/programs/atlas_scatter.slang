// conduit:targets spirv,dxil
// Writes many small RGBA8 rectangles into one mip of a texture array in a
// single dispatch. Layout and CPU reference: gpu/TextureScatter.hpp.
// Each job is four words {layer, x | y << 16, width | height << 16, byte
// offset of its texels}; texels are packed rows of RGBA8 bytes.

// Native frame-ring buffers are raw, not structured D3D12 SRVs.
[[vk::binding(0, 0)]] ByteAddressBuffer scatterData : register(t0, space0);
[[vk::binding(1, 0)]] [[vk::image_format("rgba8")]] RWTexture2DArray<float4> atlasOut : register(u1, space0);

struct PushData
{
    uint jobs;
    uint pad0;
    uint pad1;
    uint pad2;
};
[[vk::push_constant]] ConstantBuffer<PushData> push : register(b0, space15);

[numthreads(8, 8, 1)]
void csMain(uint3 id : SV_DispatchThreadID)
{
    if (id.z >= push.jobs)
        return;
    uint4 job = scatterData.Load4(id.z * 16u);
    uint width = job.z & 0xFFFFu;
    uint height = job.z >> 16u;
    if (id.x >= width || id.y >= height)
        return;
    uint texel = scatterData.Load(job.w + (id.y * width + id.x) * 4u);
    // byte / 255 converts back to the same byte when stored to UNORM8.
    float4 color = float4(float(texel & 0xFFu), float((texel >> 8u) & 0xFFu), float((texel >> 16u) & 0xFFu),
                          float(texel >> 24u)) / 255.0f;
    atlasOut[uint3((job.y & 0xFFFFu) + id.x, (job.y >> 16u) + id.y, job.x)] = color;
}
