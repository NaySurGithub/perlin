#include "world/movement/Java189Collision.hpp"
#include "world/movement/Java189Physics.hpp"
#include "world/level/Level.hpp"
#include "network/JavaTextures.hpp"
#include "network/JavaLegacyBlocks.hpp"
#include "network/JavaTeams.hpp"
#include <map>
#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>
using namespace perlin;
using namespace perlin::physics;
using namespace perlin::physics::java189;
static int checks=0;
static void Check(bool pass,const char* name){++checks;if(!pass){std::cerr<<name<<'\n';std::abort();}}
static bool Close(double a,double b){return std::abs(a-b)<1e-7;}
static uint16_t Raw(int id,int meta=0){return static_cast<uint16_t>(id*16+meta);}
struct LegacyWorld:World{
    std::map<std::array<int,3>,uint16_t> blocks;
    bool ground=false;
    uint16_t Get(int x,int y,int z)const{auto i=blocks.find({x,y,z});return i!=blocks.end()?i->second:ground&&y==0?Raw(1):0;}
    BlockShape Query(int x,int y,int z)const override{return LegacyCollision(Get(x,y,z),x,y,z,[&](int a,int b,int c){return Get(a,b,c);});}
};
static std::string Base64(std::string_view in){constexpr std::string_view alphabet="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";std::string out;for(size_t i=0;i<in.size();i+=3){unsigned n=static_cast<unsigned char>(in[i])<<16;if(i+1<in.size())n|=static_cast<unsigned char>(in[i+1])<<8;if(i+2<in.size())n|=static_cast<unsigned char>(in[i+2]);out+=alphabet[(n>>18)&63];out+=alphabet[(n>>12)&63];out+=i+1<in.size()?alphabet[(n>>6)&63]:'=';out+=i+2<in.size()?alphabet[n&63]:'=';}return out;}
int main(){
    LegacyWorld w;auto shape=[&](int id,int m=0){w.blocks[{0,1,0}]=Raw(id,m);return w.Query(0,1,0);};
    Check(shape(0).Empty(),"air");Check(shape(30).Empty()&&shape(30).web,"web");Check(shape(8,5).fluidDepth==5,"water level");
    for(int m=0;m<16;m++){auto b=shape(44,m).boxes.at(0);Check(Close(b.y0,(m&8)?0.5:0)&&Close(b.y1,(m&8)?1:0.5),"slab metadata");}
    for(int m=0;m<8;m++){auto b=shape(78,m);Check(m==0?b.Empty():Close(b.boxes.at(0).y1,m/8.0),"snow layer");}
    for(int m=0;m<8;m++){auto b=shape(53,m);Check(b.boxes.size()==3,"straight stair three boxes");double volume=0;for(auto a:b.boxes)volume+=(a.x1-a.x0)*(a.y1-a.y0)*(a.z1-a.z0);Check(Close(volume,.75),"stair volume");}
    w.blocks[{1,1,0}]=Raw(53,2);Check(shape(53,0).boxes.size()==2,"outer stair corner");w.blocks.clear();w.blocks[{-1,1,0}]=Raw(53,2);Check(shape(53,0).boxes.size()==4,"inner stair corner");w.blocks.clear();
    w.blocks[{0,2,0}]=Raw(64,8);auto b=shape(64,0).boxes[0];Check(Close(b.x1,3.0/16),"closed door");Check(Close(w.Query(0,2,0).boxes[0].x1,b.x1),"upper half follows lower");
    b=shape(64,4).boxes[0];Check(Close(b.z1,3.0/16),"open door left hinge");w.blocks[{0,2,0}]=Raw(64,9);b=w.Query(0,1,0).boxes[0];Check(Close(b.z0,13.0/16),"open door right hinge");w.blocks.clear();
    Check(shape(107,4).Empty(),"open gate");Check(Close(shape(107).boxes[0].y1,1.5),"closed gate");
    w.blocks[{1,1,0}]=Raw(1);auto f=shape(85);Check(f.boxes[0].x1==1&&f.boxes[0].y1==1.5,"fence connection");w.blocks.clear();
    Check(shape(102).boxes.size()==2,"isolated pane");w.blocks[{1,1,0}]=Raw(20);Check(shape(102).boxes.size()==1&&shape(102).boxes[0].x1==1,"pane connected to glass");w.blocks.clear();
    Check(Close(shape(81).boxes[0].y1,.9375),"cactus");Check(Close(shape(88).speedFactor,.4)&&Close(shape(88).boxes[0].y1,.875),"soul sand");Check(Close(shape(165).friction,.8),"slime friction");Check(Close(shape(79).friction,.98),"ice friction");Check(shape(65,2).climbable,"ladder");
    // Raw legacy states survive renderer aliases and partial updates, and follow Level ownership.
    Level level;Check(!level.HasJavaStates(),"bedrock fast path");Check(level.EnsureChunk(-1,2),"create column");JavaChunkStates raw;auto section=std::make_shared<JavaChunkStates::Section>();(*section)[(7*16+4)*16+13]=Raw(53,1);raw.sections[1]=section;level.SetJavaStates(-1,2,raw,2,true);Check(level.GetJavaBlock(-3,23,36)==Raw(53,1),"negative chunk coordinates");
    level.SetJavaBlock(-3,23,36,0,Raw(53,6));Check(level.GetJavaBlock(-3,23,36)==Raw(53,6)&&(*section)[(7*16+4)*16+13]==Raw(53,1),"same mapped ID raw change and immutable COW");
    level.SetJavaStates(-1,2,{},4,false);Check(level.GetJavaBlock(-3,23,36)==Raw(53,6),"partial section retains prior data");
    level.SetJavaStates(-1,2,{},0,true);Check(level.GetJavaBlock(-3,23,36)==0,"full section clears prior data");
    Level next;next.TakeFrom(level);Check(next.HasJavaStates()&&!level.HasJavaStates(),"world transfer");next.Clear();Check(!next.HasJavaStates()&&!next.GetJavaBlock(-3,23,36),"clear returns to bedrock fast path");
    // Tick reference constants and web/soul-sand movement ordering.
    w.blocks.clear();w.ground=true;State s;s.x=s.z=.5;s.y=1;s.onGround=true;s.vy=-.0784;Controls c;c.forward=1;
    Tick(s,c,w);const float fr=.6f*.91f;float accel=.1f*(.16277136f/(fr*fr*fr));Check(Close(s.z,.5+(.98f*accel))&&Close(s.vz,(.98f*accel)*fr),"first flat ground tick");
    s={};s.x=s.z=.5;s.y=1;s.onGround=true;c={};c.jump=true;Tick(s,c,w);Check(Close(s.y,1+double(.42f))&&Close(s.vy,(double(.42f)-.08)*.98f),"first jump tick");
    w.blocks[{0,1,0}]=Raw(30);s={};s.x=s.z=.5;s.y=1;s.vx=.1;Move(s,w,.1,0,0,false,false);Check(s.javaWebPending&&Close(s.x,.6),"web schedules next motion");Move(s,w,.1,0,0,false,false);Check(Close(s.x,.625)&&Close(s.vx,0),"web next motion quarter speed");
    w.blocks.clear();w.blocks[{0,0,0}]=Raw(88);s={};s.x=s.z=.5;s.y=.875;s.vx=.1;Move(s,w,.1,0,0,false,false);Check(Close(s.vx,.04),"soul sand callback");
    w.blocks.clear();w.blocks[{0,1,0}]=Raw(8,0);w.blocks[{1,1,0}]=Raw(8,3);s={};s.x=s.z=.5;s.y=1;c={};auto water=Sense(w,s);Check(water.water&&water.flowX>0,"water current direction");Tick(s,c,w);Check(s.x>.5,"water current acceleration");
    using namespace perlin::java;
    Check(CanonicalUuid("ABCDEF01234567890123456789ABCDEF")=="abcdef01-2345-6789-0123-456789abcdef","uuid format");
    Check(DefaultSlim("00000000-0000-0000-0000-000000000001")&&!DefaultSlim("00000000-0000-0000-0000-000000000000"),"UUID Steve/Alex parity");
    std::string hash(64,'a');std::string url="http://textures.minecraft.net/texture/"+hash;
    Check(TexturePath(url)=="/texture/"+hash,"legacy CDN upgraded");Check(TexturePath("https://textures.minecraft.net.evil.test/texture/"+hash).empty(),"host rejection");Check(TexturePath(url+"?token=x").empty(),"query rejection");
    const auto tex=ParseTextures(Base64("{\"textures\":{\"SKIN\":{\"url\":\""+url+"\",\"metadata\":{\"model\":\"slim\"}},\"CAPE\":{\"url\":\"https://textures.minecraft.net/texture/"+std::string(64,'b')+"\"}}}"),"00000000-0000-0000-0000-000000000000");
    Check(tex.slim&&tex.skin=="/texture/"+hash&&tex.cape=="/texture/"+std::string(64,'b'),"skin and cape property decode");
    std::string decoded;Check(!DecodeTextureBase64("b===",decoded)&&!DecodeTextureBase64("YQ==YQ==",decoded)&&DecodeTextureBase64("YQ==",decoded)&&decoded=="a","base64 validation");
    std::string png("\x89PNG\r\n\x1a\n",8);png.resize(33);png[11]=13;png.replace(12,4,"IHDR");png[19]=64;png[23]=64;Check(ValidTexturePng(png,false)&&!ValidTexturePng(png,true),"PNG size check");png[23]=32;Check(ValidTexturePng(png,true)&&ValidTexturePng(png,false),"legacy skin and cape size");png[16]=127;Check(!ValidTexturePng(png,false),"oversized texture rejected");
    // Actual legacy metadata and context: rendering must select the same shapes as collision.
    auto prop=[](const Properties& p,std::string_view key){for(const auto& [k,v]:p)if(k==key)return v;return std::string{};};
    const auto empty=[](int,int,int){return uint16_t(0);};
    for(int meta=0;meta<16;++meta){
        auto bed=LegacyProperties(Raw(26,meta));
        Check(prop(bed,"head_piece_bit")==std::to_string((meta>>3)&1),"bed half");
        Check(prop(bed,"direction")==std::to_string(meta&3),"bed direction");
        auto button=LegacyProperties(Raw(77,meta));
        constexpr int faces[]={0,5,4,3,2,1,1,1};
        Check(prop(button,"facing_direction")==std::to_string(faces[meta&7]),"button face");
        Check(prop(button,"button_pressed_bit")==std::to_string((meta>>3)&1),"button pressed");
    }
    auto stairs=LegacyAppearance(Raw(53),[](int x,int y,int z){return x==1&&y==0&&z==0?Raw(53,2):uint16_t(0);});
    Check(prop(stairs.second,"corner").starts_with("outer_"),"outer stair render state");
    stairs=LegacyAppearance(Raw(53),[](int x,int y,int z){return x==-1&&y==0&&z==0?Raw(53,2):uint16_t(0);});
    Check(prop(stairs.second,"corner").starts_with("inner_"),"inner stair render state");
    Check(prop(LegacyAppearance(Raw(53),empty).second,"corner")=="none","straight stair render state");
    auto fence=LegacyAppearance(Raw(85),[](int x,int y,int z){return x==1&&y==0&&z==0?Raw(1):uint16_t(0);});
    Check(prop(fence.second,"connection_east")=="1"&&prop(fence.second,"connection_west")=="0","fence faces");
    for(int low=0;low<8;++low)for(int upper=8;upper<12;++upper){
        auto a=LegacyAppearance(Raw(64,low),[&](int,int y,int){return y==1?Raw(64,upper):uint16_t(0);});
        auto b=LegacyAppearance(Raw(64,upper),[&](int,int y,int){return y==-1?Raw(64,low):uint16_t(0);});
        Check(prop(a.second,"cardinal_direction")==prop(b.second,"cardinal_direction")&&prop(a.second,"open_bit")==prop(b.second,"open_bit")&&prop(a.second,"door_hinge_bit")==prop(b.second,"door_hinge_bit"),"door halves agree");
    }
    w.blocks.clear();w.ground=false;s={};s.x=s.z=.5;s.y=10;c={};c.flying=true;c.sneak=true;
    Tick(s,c,w);Check(Close(s.y,10-double(3.f*c.flySpeed)),"flight sneak descends");
    s={};s.x=s.z=.5;s.y=10;c.jump=true;Tick(s,c,w);Check(Close(s.y,10),"flight up/down cancels");
    s={};s.x=s.z=.5;s.y=10;c={};c.flying=true;c.forward=1;Tick(s,c,w);double forwardFlight=s.z-.5;
    s={};s.x=s.z=.5;s.y=10;c.sneak=true;Tick(s,c,w);Check(Close(s.z-.5,forwardFlight*.3),"flight sneak horizontal movement");
    TeamBook book;TeamUpdate team;team.id="sidebar";team.mode=0;team.prefix="Prefix";team.suffix="Suffix";const std::string marker=" \xf0\x9f\x92\xa3";team.members={marker};book.Apply(team);
    Check(book.FormatSidebar(marker)=="Prefix Suffix"&&book.Find(marker)!=nullptr,"scoreboard invisible identity preserved");
    Check(LegacySidebarKey("abc\xe2\x96\xa0")=="abc\xe2\x96\xa0","legacy BMP glyph retained");
    s={};s.x=.5;s.y=1;s.z=.5;
    PushFromEntity(s,{.7,1,.2,1.3,2.8,.8});
    Check(Close(s.vx,-.5/static_cast<float>(std::sqrt(.5))*double(.05f))&&Close(s.vz,0),"vanilla entity push");
    s.vx=0;PushFromEntity(s,{10,1,.2,10.6,2.8,.8});Check(s.vx==0,"distant entity does not push");
    s.vx=0;PushFromEntity(s,{.2,1,.2,.8,2.8,.8});Check(s.vx==0,"coincident entity does not push");
    std::cout<<checks<<" Java collision, raw chunk states, movement and texture checks passed\n";
}
