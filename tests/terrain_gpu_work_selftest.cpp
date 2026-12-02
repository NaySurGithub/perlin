// Null-backend integration test. It validates real buffer uploads and the CPU
// scheduling/cache decisions; null does not execute shader instructions.
#include "client/systems/renderer/gpu/GpuTerrain.hpp"
#include "client/systems/renderer/gpu/TerrainVertexPacking.hpp"
#include "client/systems/renderer/gpu/TerrainIndexPattern.hpp"
#include <cstdio>
#include <cstring>
using namespace perlin;
using namespace perlin::gpu;
namespace {
    void Put(std::vector<uint8_t>& v, uint32_t n, unsigned bytes) {
        for (unsigned i=0;i<bytes;++i) v.push_back(static_cast<uint8_t>(n>>(8*i)));
    }
    std::vector<uint8_t> Pack() {
        std::vector<uint8_t> index;
        Put(index,0,2); Put(index,2,4);
        for (const char* name:{"terrain_cull","hiz_build"}) {
            const auto n=std::strlen(name); Put(index,static_cast<uint32_t>(n),2);
            index.insert(index.end(),name,name+n);
            Put(index,0,4); Put(index,0,2); Put(index,1,1); Put(index,2,1); Put(index,1,1);
            Put(index,0,1); Put(index,0,4); Put(index,4,4);
        }
        std::vector<uint8_t> p; Put(p,0x48534443,4); Put(p,1,4); Put(p,static_cast<uint32_t>(index.size()),4); Put(p,0,4);
        p.insert(p.end(),index.begin(),index.end()); Put(p,0x07230203,4);
        return p;
    }
    Tessellator Quad(bool exact, unsigned count = 1, unsigned sections = 1) {
        Tessellator t; t.Begin(); t.EnterSection(0);
        constexpr float p[4][3]={{0,0,0},{1,0,0},{1,0,1},{0,0,1}};
        constexpr float c[4][3]={{1,1,1},{1,1,1},{1,1,1},{1,1,1}};
        constexpr float lo=1.f/4096.f, hi=31.f/4096.f;
        const float end=exact?hi:0.0031234f;
        const float uv[4][2]={{lo,lo},{end,lo},{end,end},{lo,end}};
        for(unsigned sy=0;sy<sections;++sy){
            t.EnterSection(static_cast<int>(sy));
            float pos[4][3];std::memcpy(pos,p,sizeof(pos));
            for(auto& v:pos)v[1]+=16.f*sy;
            for (unsigned i=0;i<count;++i) t.AddQuad(pos,c,uv,false,0.f,15.f);
        }
        t.End(); return t;
    }
}
int main() {
    Gpu g; GpuSettings s; s.api=conduit::api::none;s.width=s.height=64;s.offscreen=true;s.terrainPageBytes=16ull<<20;
    const auto pack=Pack(); std::string error;
    if(!g.Init(s,pack,&error)) {std::printf("null init: %s\n",error.c_str());return 77;}
    ChunkMeshStore meshes; meshes.Init(g); meshes.SetVertexStride(kCompactVertexBytes); meshes.SetHalfUvPacking(true);
    GpuTerrain terrain;
    if(!terrain.Init(g,meshes)) return 1;
    g.BeginFrame();
    auto a=Quad(true), b=Quad(false);
    if(!std::ranges::all_of(a.Vertices(),HalfUv)||std::ranges::all_of(b.Vertices(),HalfUv))return 2;
    meshes.Update(false,0,0,16,a,1); meshes.Update(false,1,0,16,b,1);
    if(meshes.Chunks()!=2||meshes.Pages()!=2)return 3;
    bool packed=false,full=false;
    for(const auto& [key,chunk]:meshes.ChunkMap()) {
        (void)key; const auto stride=meshes.VertexStride(chunk.page);
        packed|=stride==24; full|=stride==28;
        if(stride!=(chunk.cx==0?24u:28u))return 4;
    }
    if(!packed||!full||!meshes.PackedVertexBytes())return 5;
    // Real GPU staging and readback in the null backend, both vertex layouts.
    for(const auto& [key,chunk]:meshes.ChunkMap()) {
        (void)key;
        const auto stride=meshes.VertexStride(chunk.page);
        const auto& tess=chunk.cx==0?a:b;
        const auto& idx=tess.Indices(RenderLayer::Solid);
        const unsigned order[4]={idx[0],idx[1],idx[2],idx[5]};
        const uint64_t end=uint64_t{chunk.vOff+4}*stride;
        const std::array<Gpu::BufferSource,1> sources{{{meshes.Vertices(chunk.page),conduit::state::vertex_buffer,end}}};
        const auto read=g.ReadBuffers(sources);
        if(read.size()!=1||read[0].size()!=end)return 12;
        std::array<uint8_t,28> expected{};
        for(unsigned i=0;i<4;++i) {
            const auto& vertex=tess.Vertices()[order[i]];
            if(stride==24)PackHalfUv(vertex,expected.data());
            else std::memcpy(expected.data(),&vertex,stride);
            if(std::memcmp(read[0].data()+uint64_t{chunk.vOff+i}*stride,expected.data(),stride))return 13;
        }
    }

    const uint64_t epoch=meshes.MeshEpoch(); meshes.Update(false,0,0,16,a,1);meshes.Remove(false,100,100);
    if(epoch!=meshes.MeshEpoch())return 6;
    GpuTerrain::FrameInput in{}; in.caveCulling=false; in.faceCull=false;
    for(auto& plane:in.frustum.planes) plane[3]=1.f;
    const auto record=[&](bool reused, bool shadow=false) {
        if(!terrain.Prepare(in)) return false;
        if(shadow)terrain.CullShadows(in.frustum.planes,0,1);
        auto* list=g.Dev().acquire_command_list(conduit::queue_type::graphics); if(!list)return false;
        conduit::fence_op ready{};g.FlushAtFrameStart(*list,&ready);
        terrain.RecordEarly(*list);
        const bool ok=terrain.ReusedEarly()==reused;
        g.FlushRings();g.SubmitFrameGraphics(*list,ready);terrain.CommitFrame();return ok;
    };
    if(!record(false))return 7;
    if(terrain.Debug().commandCapacity != 4096)return 24;
    g.EndFrame();
    for(int i=0;i<4;++i){g.BeginFrame();if(!record(true))return 8;g.EndFrame();}
    g.BeginFrame();if(!record(true,true))return 31;g.EndFrame();
    g.BeginFrame();if(!record(true))return 32;g.EndFrame();
    g.BeginFrame();in.camera[0]=1.f;if(!record(false))return 9;g.EndFrame();
    g.BeginFrame();meshes.Update(false,0,0,16,a,2);if(!record(false))return 10;g.EndFrame();
    g.BeginFrame();if(!record(true))return 11;g.EndFrame();
    g.BeginFrame();
    if(!terrain.LocalIndices() || !meshes.LocalIndices())return 14;
    const uint64_t bytes=uint64_t{kLocalIndexCount}*sizeof(uint16_t);
    const std::array<Gpu::BufferSource,1> sources{{{meshes.LocalIndices(),conduit::state::index_buffer,bytes}}};
    const auto read=g.ReadBuffers(sources);
    if(read.size()!=1 || read[0].size()!=bytes)return 15;
    constexpr unsigned corners[]={0,1,2,0,2,3};
    for(uint32_t q=0;q<kLocalQuadCount;++q) for(unsigned i=0;i<6;++i){
        uint16_t got=0;std::memcpy(&got,read[0].data()+(q*6+i)*2,2);
        if(got!=q*4+corners[i])return 16;
    }
    const uint64_t oldPagePattern=(16ull<<20)/24/4*6*4;
    if(meshes.IndexBytes()>=oldPagePattern)return 17;
    std::printf("small-world index allocation: %llu bytes; old 16 MiB page would reserve at least %llu bytes\n", static_cast<unsigned long long>(meshes.IndexBytes()), static_cast<unsigned long long>(oldPagePattern));
    auto large=Quad(true,kLocalQuadCount+19);
    meshes.Update(false,2,0,16,large,1);
    if(!record(false))return 18;
    const auto tally=terrain.RunReference(in,false);
    if(tally.indices!=uint64_t{kLocalQuadCount+21}*6 || tally.commands!=4)return 19;
    g.EndFrame();
    g.BeginFrame();
    in.occlusion=true;in.compactOcclusion=true;in.depthWidth=1920;in.depthHeight=1080;
    if(!terrain.Prepare(in)||!terrain.Occluding()||!terrain.CompactOcclusion())return 20;
    uint64_t packedBytes=0,fullBytes=0;
    for(uint32_t w=960,h=540;;w=(w+1)/2,h=(h+1)/2){packedBytes+=uint64_t{(w+1)/2}*h*4;fullBytes+=uint64_t{w}*h*4;if(w==1&&h==1)break;}
    if(terrain.HizBytes()!=packedBytes)return 33;
    std::printf("1080p pyramid allocation: %llu -> %llu bytes\n",(unsigned long long)fullBytes,(unsigned long long)packedBytes);
    conduit::texture_desc td{};td.width=in.depthWidth;td.height=in.depthHeight;
    td.format=conduit::format::d32_float;td.usage=conduit::texture_usage::depth_target|conduit::texture_usage::sampled;
    const auto depth=g.Dev().create_texture(td);if(!depth)return 21;
    auto* cmd=g.Dev().acquire_command_list(conduit::queue_type::graphics);if(!cmd)return 22;
    conduit::fence_op ready{};g.FlushAtFrameStart(*cmd,&ready);terrain.RecordEarly(*cmd);
    terrain.RecordLate(*cmd,depth);
    if(terrain.GetStats().hizDispatches!=3)return 23;
    g.FlushRings();g.SubmitFrameGraphics(*cmd,ready);terrain.CommitFrame();g.EndFrame();
    g.Dev().wait_idle();g.ForgetTexture(depth);g.Dev().destroy(depth);
    std::puts("1080p depth pyramid records three dispatches");
    g.BeginFrame();
    in.occlusion=false;in.depthWidth=in.depthHeight=0;
    const uint32_t originalRecords = terrain.RecordCount();
    for(int i=0;i<520;++i) meshes.Update(false,10+i%32,10+i/32,16,a,1);
    if(!record(false)||!terrain.NearFirst())return 25;
    std::vector<GpuTerrain::Draw> draws;
    terrain.Draws(RenderLayer::Solid,false,draws);
    const auto d=terrain.Debug();
    if(draws.empty()||draws.size()%2)return 26;
    for(size_t i=0;i<draws.size()/2;++i){
        const auto& near=draws[i];const auto& far=draws[i+draws.size()/2];
        if(near.page!=far.page||near.maxDraws!=far.maxDraws||near.commandOffset!=far.commandOffset+uint64_t{d.commandCapacity}*20||near.countOffset!=far.countOffset+uint64_t{d.bucketCount}*12)return 27;
    }
    if(terrain.RunReference(in,false).indices!=uint64_t{kLocalQuadCount+541}*6)return 28;
    g.EndFrame();
    std::puts("near-first stream bounds and ordering passed");
    g.BeginFrame();
    for(int i=519;i>=0;--i) meshes.Remove(false,10+i%32,10+i/32);
    if(!record(false)||terrain.RecordCount()!=originalRecords||terrain.LiveRecordCount()!=originalRecords)return 29;
    if(terrain.RunReference(in,false).indices!=uint64_t{kLocalQuadCount+21}*6)return 30;
    g.EndFrame();
    std::puts("streamed-out records trimmed without changing surviving geometry");
    g.BeginFrame();
    const auto many=Quad(true,1,8);
    for(int i=0;i<520;++i)meshes.Update(false,10+i%32,10+i/32,16,many,1);
    if(!record(false)||!terrain.GroupedCull())return 34;
    uint32_t live=0,end=0;
    for(const auto& row:terrain.ChunkTable()){
        if(row.start<end||row.count==0||row.start+row.count>terrain.RecordCount())return 35;
        live+=row.count;end=row.start+row.count;
    }
    if(live!=terrain.LiveRecordCount()||live<4000)return 36;
    std::printf("grouped cull: %zu chunks, %u live records\n",terrain.ChunkTable().size(),live);
    g.EndFrame();
    g.BeginFrame();
    for(int i=0;i<100;++i)meshes.Remove(false,10+i%32,10+i/32);
    if(!record(false)||!terrain.GroupedCull())return 37;
    live=0;end=0;for(const auto& row:terrain.ChunkTable()){if(row.start<end)return 38;live+=row.count;end=row.start+row.count;}
    if(live!=terrain.LiveRecordCount()||terrain.RecordCount()<=live)return 39;
    g.EndFrame();
    g.BeginFrame();if(!record(true,true)||!terrain.GetStats().groupedShadowRows)return 40;g.EndFrame();
    std::printf("grouped shadow dispatch selected %u chunk rows\n",terrain.GetStats().groupedShadowRows);
    for(const auto& row:terrain.ChunkTable())for(uint32_t i=row.start;i<row.start+row.count;++i){
        const auto& r=terrain.RecordData()[i];uint64_t total=0;uint32_t mask=0;
        for(unsigned j=0;j<7;++j){total+=r.faces[j];if(r.faces[j])mask|=1u<<j;}
        if(((r.flags>>1)&127u)!=mask || (total<=0xffffffu&&r.flags>>8!=total) || row.pad!=r.caveSlot)return 41;
    }
    // Stationary adaptive probe may cross its normal 32-frame cadence;
    // unchanged camera/mesh/cave inputs must not trigger another CPU scan.
    in.adaptiveOcclusion=true;in.occlusion=true;in.depthWidth=1920;in.depthHeight=1080;
    unsigned probes=0, paramUploads=0;
    for(unsigned i=0;i<65;++i){g.BeginFrame();if(!terrain.Prepare(in))return 42;probes+=terrain.GetStats().occlusionProbes;
        paramUploads += terrain.GetStats().paramUploads;
        auto* list=g.Dev().acquire_command_list(conduit::queue_type::graphics);if(!list)return 43;
        conduit::fence_op ready{};g.FlushAtFrameStart(*list,&ready);terrain.RecordEarly(*list);
        if(terrain.Occluding())terrain.RecordLate(*list,{});
        g.FlushRings();g.SubmitFrameGraphics(*list,ready);terrain.CommitFrame();g.EndFrame();}
    if(probes!=1 || paramUploads>g.Frames())return 44;
    std::printf("65 stationary adaptive frames: %u CPU probe, %u constant uploads\n",probes,paramUploads);
    std::puts("grouped cull table excludes freed ranges; stationary camera reuse survives shadow cull");
    // Verify the third packed layout alongside both existing formats. The
    // translucent centers must use the original positions, not half bytes.
    g.BeginFrame(); meshes.SetHalfPositionPacking(true);
    Tessellator layers; layers.Begin();
    constexpr float uv[4][2]={{1.f/4096.f,1.f/4096.f},{31.f/4096.f,1.f/4096.f},
                              {31.f/4096.f,31.f/4096.f},{1.f/4096.f,31.f/4096.f}};
    constexpr float c[4][3]={{1,1,1},{1,1,1},{1,1,1},{1,1,1}};
    for(int sy=0;sy<4;++sy){
        layers.EnterSection(sy);
        layers.AddVisibility(sy,0x7fffu);
        for(RenderLayer layer:{RenderLayer::Solid,RenderLayer::Cutout,RenderLayer::CutoutCull,RenderLayer::Translucent}){
            layers.SetLayer(layer);
            const float y=sy*16.f;
            float pos[4][3]={{0,y,0},{1,y,0},{1,y,1},{0,y,1}};
            layers.AddQuad(pos,c,uv,false,0.f,15.f);
            if(layer==RenderLayer::Translucent){for(auto& v:pos)v[0]+=3.f;layers.AddQuad(pos,c,uv,false,0.f,15.f);}
        }
    }
    layers.End();
    if(!std::ranges::all_of(layers.Vertices(),[](const Vertex& v){return HalfUv(v)&&HalfPosition(v);}))return 45;
    meshes.Update(false,90,90,16,layers,1);
    const auto& chunk=meshes.ChunkMap().at(ChunkMeshStore::KeyOf(90,90));
    if(meshes.VertexStride(chunk.page)!=kHalfPositionUvVertexBytes||!meshes.HalfPositionVertexBytes())return 46;
    const auto& layout=LayoutInfo(TerrainLayoutForStride(20));
    if(layout.stride!=20||layout.attributeCount!=4||layout.attributes[0].format!=conduit::format::rgba16_float)return 47;
    // Compare all non-sorted solid vertices byte for byte.
    const auto endBytes=uint64_t{chunk.vOff+chunk.vCount}*20;
    const std::array<Gpu::BufferSource,1> packedSource{{{meshes.Vertices(chunk.page),conduit::state::vertex_buffer,endBytes}}};
    const auto packedRead=g.ReadBuffers(packedSource);
    const auto& indices=layers.Indices(RenderLayer::Solid);
    if(packedRead.size()!=1||packedRead[0].size()!=endBytes)return 48;
    for(size_t q=0;q<indices.size()/6;++q){
        const uint32_t order[4]={indices[q*6],indices[q*6+1],indices[q*6+2],indices[q*6+5]};
        for(unsigned k=0;k<4;++k){
            std::array<uint8_t,20> expected{};PackHalfPositionUv(layers.Vertices()[order[k]],expected.data());
            const size_t vertex=chunk.iOff[static_cast<size_t>(RenderLayer::Solid)]/6*4+q*4+k;
            if(std::memcmp(packedRead[0].data()+vertex*20,expected.data(),20))return 49;
        }
    }
    if(!chunk.sort || chunk.sort->centers.size()!=24)return 50;
    for(size_t q=0;q<8;++q){
        const float* center=&chunk.sort->centers[q*3];
        if((center[0]!=0.5f && center[0]!=3.5f)||center[2]!=0.5f||center[1]!=float((q/2)*16))return 51;
    }
    in.occlusion=false;in.adaptiveOcclusion=false;
    if(!record(false)||!terrain.GroupedCull()||terrain.SharedLayerRecords()!=8)return 52;
    bool found=false;
    for(const auto& row:terrain.ChunkTable())if(row.chunkX==90&&row.chunkZ==90){
        if(row.count!=12||!(row.flags&2u))return 53;
        found=true;
        for(uint32_t j=0;j<row.count;j+=3){
            const auto* records=terrain.RecordData()+row.start+j;
            if(records[0].SectionLayers()!=3||records[1].SectionLayers()!=0||records[2].SectionLayers()!=0)return 54;
            for(unsigned k=1;k<3;++k)if(records[k].CaveBit()!=records[0].CaveBit()||
                records[k].minY!=records[0].minY||records[k].maxY!=records[0].maxY||
                records[k].bucket==records[0].bucket)return 55;
        }
    }
    if(!found)return 56;
    g.EndFrame();
    // A nonrepresentable position keeps the 24-byte layout even with
    // exact UVs. The older full precision case is still present too.
    g.BeginFrame(); Tessellator nonExact;nonExact.Begin();nonExact.EnterSection(0);
    const float pos[4][3]={{.12345f,0,0},{1,0,0},{1,0,1},{0,0,1}};
    nonExact.AddQuad(pos,c,uv,false,0.f,15.f);nonExact.End();
    meshes.Update(false,91,90,16,nonExact,1);
    if(meshes.VertexStride(meshes.ChunkMap().at(ChunkMeshStore::KeyOf(91,90)).page)!=24)return 57;
    if(!record(false))return 58;
    g.EndFrame();
    std::puts("20/24/28-byte mixed pages, exact packed readback, translucent centers and shared layer groups passed");
    // Isolate a blended mesh whose two nearest quads swap as the camera
    // moves, while all distant quads (and the second layer) remain ordered.
    g.BeginFrame(); meshes.Clear();
    Tessellator water; water.Begin(); water.EnterSection(0); water.AddVisibility(0,0x7fffu);
    const auto blendQuad=[&](float x,float z){
        const float v[4][3]={{x,0,z},{x+1,0,z},{x+1,0,z+1},{x,0,z+1}};
        water.AddQuad(v,c,uv,false,0.f,15.f);water.PinLastQuad();
    };
    water.SetLayer(RenderLayer::Translucent);
    blendQuad(48,0); blendQuad(52,0);
    for(unsigned j=0;j<12;++j) blendQuad(50,float(j+4));
    water.SetLayer(RenderLayer::TranslucentCull);
    for(unsigned j=0;j<12;++j) blendQuad(50,float(j+4));
    water.End();
    meshes.ResortTranslucent(48.5f,0.f,.5f);
    meshes.Update(false,3,0,16,water,1);
    const auto& wchunk=meshes.ChunkMap().at(ChunkMeshStore::KeyOf(3,0));
    if(!wchunk.sort || wchunk.sort->layerQuads[0]!=14 || wchunk.sort->layerQuads[1]!=12)return 59;
    const uint32_t stride=meshes.VertexStride(wchunk.page);
    const std::array<Gpu::BufferSource,1> waterSource{{{meshes.Vertices(wchunk.page),conduit::state::vertex_buffer,
        uint64_t{wchunk.vOff+wchunk.vCount}*stride}}};
    const auto initial=g.ReadBuffers(waterSource);
    if(initial.size()!=1||initial[0].size()!=waterSource[0].bytes)return 60;
    meshes.ResortTranslucent(52.5f,0.f,.5f);
    const auto changes=meshes.LastTranslucentStats();
    if(changes.bytes!=uint64_t{2}*4*stride || changes.fullBytes!=uint64_t{26}*4*stride || changes.copies!=1 || changes.scans!=1)return 61;
    const auto after=g.ReadBuffers(waterSource);
    if(after.size()!=1 || after[0].size()!=initial[0].size())return 62;
    const auto& sc=*wchunk.sort;
    const size_t first=static_cast<size_t>(sc.firstVertex[0])*stride;
    const size_t n=static_cast<size_t>(sc.layerQuads[0])*4*stride;
    if(std::memcmp(after[0].data()+first,sc.vertices.data(),n))return 63;
    const size_t second=static_cast<size_t>(sc.firstVertex[1])*stride;
    if(std::memcmp(after[0].data()+second,initial[0].data()+second,static_cast<size_t>(sc.layerQuads[1])*4*stride))return 64;
    for(unsigned i=0;i<65;++i){meshes.ResortTranslucent(52.5f,0.f,.5f);if(meshes.LastTranslucentStats().scans)return 65;}
    std::printf("translucent updates: %llu -> %llu bytes; 65 stationary scans skipped\n",
        (unsigned long long)changes.fullBytes,(unsigned long long)changes.bytes);
    Frustum all{};for(auto& plane:all.planes)plane[3]=1.f;
    meshes.Select(all,52.5f,0.f,.5f,8,true,10.0);
    const auto cave=meshes.CaveEpoch();
    const auto epochBefore=meshes.MeshEpoch();
    meshes.Update(false,3,0,16,water,2);
    meshes.Select(all,52.5f,0.f,.5f,8,true,11.0);
    if(meshes.CaveEpoch()!=cave || meshes.MeshEpoch()==epochBefore)return 66;
    meshes.Remove(false,3,0);
    meshes.Update(false,3,0,16,water,3);
    meshes.Select(all,52.5f,0.f,.5f,8,true,12.0);
    if(meshes.CaveEpoch()==cave)return 67;
    g.EndFrame();
    std::puts("connectivity-identical mesh replacements retain cave visibility; topology changes refresh it");
    g.Dev().wait_idle(); terrain.Shutdown();meshes.Shutdown();g.Shutdown();
    std::puts("mixed vertex layouts, unchanged chunk epochs, stationary reuse, camera/mesh invalidation, local index readback and large-section splits passed");
}
