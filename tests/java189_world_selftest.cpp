#include "network/JavaAppId.hpp"
#include "network/JavaMovement.hpp"
#include "network/JavaChunks.hpp"
#include "network/JavaEntityMetadata.hpp"
#include "world/movement/Java189Physics.hpp"
#include <iostream>
#include <cstdlib>
using namespace perlin;
static void Check(bool value,const char* message){if(!value){std::cerr<<message<<'\n';std::abort();}}
struct FixtureWorld:physics::World {
    int kind=0;
    physics::BlockShape Query(int x,int y,int z)const override {
        physics::BlockShape b;
        if(y==0&&(kind!=3||x==0&&z==0)){b.boxes.push_back({0,0,0,1,1,1});b.isAir=false;}
        if(kind==1&&x==1&&y==1){b.boxes.push_back({0,0,0,1,1,1});b.isAir=false;}
        if(kind==2&&x==1&&y==1){b.boxes.push_back({0,0,0,1,.5,1});b.isAir=false;}
        if(kind==4&&y==1){b.fluid=1;b.fluidDepth=0;}
        if(kind==5&&y==0)b.surface=1;
        if(kind==6&&y==1)b.climbable=true;
        return b;
    }
};
int main(){
    using namespace java;
    Check(ResolveAppId("","","")==kDefaultAppId,"default app id");
    const std::string other="12345678-ABCD-1234-1234-0123456789AB";
    Check(ResolveAppId(other,kDefaultAppId,kDefaultAppId)=="12345678-abcd-1234-1234-0123456789ab","cli priority");
    Check(!ValidAppId("not-a-guid")&&!ValidAppId("00000000-0000-0000-0000-000000000000"),"invalid app id");
    PositionLook old{{20000000.125,64,4.5},170,15,0},next;
    Writer tele;tele.F64(.03125);tele.F64(80);tele.F64(-1.25);tele.F32(30);tele.F32(-20);tele.U8(1|4|8|16);
    Reader r{tele.bytes};Check(ReadPositionLook(r,old,next)&&next.position[0]==20000000.15625&&next.position[1]==80&&next.position[2]==3.25&&next.yaw==200&&next.pitch==-5,"relative teleport precision");
    MovementEncoder enc;Writer p;Check(enc.Encode(next,false,p)==6&&p.bytes.size()==33,"full position look");
    p={};Check(enc.Encode(next,true,p)==3&&p.bytes.size()==1,"ground only");
    next.yaw=180;p={};Check(enc.Encode(next,true,p)==5&&p.bytes.size()==9,"look only");
    next.position[0]+=.03125;p={};Check(enc.Encode(next,true,p)==4&&p.bytes.size()==25,"position only");
    for(int i=0;i<19;i++){p={};Check(enc.Encode(next,true,p)==3,"stationary tick");}p={};Check(enc.Encode(next,true,p)==4,"position heartbeat");
    const auto j=JavaCell(3,7,12),q=PerlinCell(3,7,12);Check(j!=q,"coordinate fixture");
    Bytes col(ColumnBytes(5,true,true));col[j*2]=0x31;col[j*2+1]=1;col[8192*2+j/2]=0xa5;col[8192*2+2048*2+j/2]=0xc7;col[col.size()-256+12*16+3]=42;
    Reader chunk{col};bool section=false,light=false,biome=false;
    Check(DecodeColumn(chunk,5,true,true,[&](int y,const auto& raw){if(y==0){std::array<uint16_t,4096> map{};ReorderSection(raw,map,[](auto x){return x;});section=map[q]==0x131;}},[&](auto raw){biome=ExpandBiomes(raw)[q]==42;},[&](int y,const auto& data){if(y==0)light=data[j]==((j&1)?0xca:0x75);}),"chunk decode");
    Check(section&&light&&biome,"asymmetric coordinates and packed lighting");
    Writer meta;meta.U8(0);meta.U8(0x28);meta.U8(0x61);meta.F32(12.5f);meta.U8(0x82);meta.String("Test");meta.U8(0xaa);meta.U16(276);meta.U8(1);meta.U16(5);meta.U8(0);meta.U8(127);
    Reader mr{meta.bytes};std::vector<Metadata> m;Check(ReadMetadata(mr,m)&&m.size()==4&&m[0].integer==40&&m[1].real==12.5&&m[2].text=="Test"&&m[3].item.id==276,"metadata decode");meta.bytes.pop_back();Reader bad{meta.bytes};Check(!ReadMetadata(bad,m),"metadata terminator");
    Check(std::abs(AttributeValue(.1,{.02,.5,0},1.3)-.234)<1e-10,"attribute operation order");
    Check(LegacyBlock(44*16+5)=="minecraft:stone_brick_slab"&&LegacyProperties(53*16+6)[1].second=="1","legacy state");
    using namespace physics;using namespace physics::java189;
    FixtureWorld w;State s;s.x=s.z=.5;s.y=1;s.onGround=true;s.vy=-.0784;Controls c;c.forward=1;
    for(int i=0;i<10;i++)Tick(s,c,w);Check(s.z>1.5&&s.onGround&&std::abs(s.y-1)<1e-9,"walk on ground");
    c.jump=true;c.sprint=true;double before=s.y;Tick(s,c,w);Check(s.y>before+.4&&s.vy>0,"sprint jump");c.jump=false;for(int i=0;i<30;i++)Tick(s,c,w);Check(s.onGround&&std::abs(s.y-1)<1e-9,"landing");
    w.kind=1;s={};s.x=s.z=.5;s.y=1;s.onGround=true;s.vx=.7;s.vy=-.08;Move(s,w,s.vx,s.vy,0,false,false);Check(s.x<=.700001&&s.horizontalCollision,"wall clipping");
    w.kind=2;s={};s.x=s.z=.5;s.y=1;s.onGround=true;s.vx=.7;s.vy=-.08;Move(s,w,s.vx,s.vy,0,false,false);Check(s.x>1&&std::abs(s.y-1.5)<1e-8,"half slab step");
    w.kind=3;s={};s.x=s.z=.5;s.y=1;s.onGround=true;s.vx=1;s.vy=-.08;Move(s,w,s.vx,s.vy,0,true,false);Check(s.x<1.31,"sneak ledge");
    w.kind=4;s={};s.x=s.z=.5;s.y=1;s.vy=0;c={};c.jump=true;Tick(s,c,w);Check(s.inWater&&s.y>1,"water jump");
    w.kind=5;s={};s.x=s.z=.5;s.y=1.1;s.vy=-.4;Move(s,w,0,s.vy,0,false,false);Check(s.vy>0&&s.onGround,"slime rebound");
    w.kind=6;s={};s.x=s.z=.5;s.y=1.5;s.vy=-.5;c={};c.sneak=true;Tick(s,c,w);Check(s.onClimbable&&s.y>=1.49,"ladder sneak hold");
    std::cout<<"Java 1.8.9 app ID, teleport, movement packets, chunk coordinates and light, metadata, attributes, legacy states and physics fixtures passed\n";
}
