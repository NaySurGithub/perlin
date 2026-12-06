#pragma once
#include "network/JavaProtocol.hpp"
#include <array>
#include <cmath>
#include <optional>
#include "util/JsonValue.hpp"
#include <string>

namespace perlin::java {
    struct BlockBreakAnimation {
        uint32_t entity;
        int x=0,y=0,z=0;
        uint8_t stage=255;
        bool Clear() const {return stage>9;}
    };
    inline bool ReadBreakAnimation(Reader& in,BlockBreakAnimation& out){
        out.entity=in.Var();in.Position(out.x,out.y,out.z);out.stage=in.U8();
        return in.ok&&in.Remaining()==0;
    }
    struct NamedSound {
        std::string name;
        double x=0,y=0,z=0;
        float volume=1,pitch=1;
    };
    inline bool ReadNamedSound(Reader& in,NamedSound& out){
        out.name=in.String(1024);
        out.x=static_cast<int32_t>(in.U32())/8.0;
        out.y=static_cast<int32_t>(in.U32())/8.0;
        out.z=static_cast<int32_t>(in.U32())/8.0;
        out.volume=in.F32();out.pitch=in.U8()/63.0f;
        return in.ok&&in.Remaining()==0&&std::isfinite(out.volume)&&out.volume>=0&&out.volume<=1024;
    }
    struct BlockAction {
        int x=0,y=0,z=0;
        uint8_t action=0,value=0;
        uint32_t block=0;
        bool ChestLid() const {return action==1&&(block==54||block==130||block==146);}
    };
    inline bool ReadBlockAction(Reader& in,BlockAction& out){
        in.Position(out.x,out.y,out.z);out.action=in.U8();out.value=in.U8();out.block=in.Var();
        return in.ok&&in.Remaining()==0&&out.y>=0&&out.y<256&&out.block<=4095;
    }
    struct WorldEffect {
        uint32_t id=0;int x=0,y=0,z=0;uint32_t data=0;bool global=false;
        uint16_t BreakState() const {return static_cast<uint16_t>(((data&0xfff)<<4)|((data>>12)&15));}
    };
    inline bool ReadWorldEffect(Reader& in,WorldEffect& out){
        out.id=in.U32();in.Position(out.x,out.y,out.z);out.data=in.U32();out.global=in.U8()!=0;
        return in.ok&&in.Remaining()==0;
    }
    struct ParticleBurst {
        uint32_t id=0;bool longDistance=false;
        std::array<float,3> position{},offset{};
        float speed=0;uint32_t count=0;
        std::array<uint32_t,2> extra{};
        size_t ExtraCount()const{return id==36?2:(id==37||id==38?1:0);}
        uint16_t BlockState() const {return static_cast<uint16_t>(((extra[0]&0xfff)<<4)|((extra[0]>>12)&15));}
        bool IsBlock()const{return id==37||id==38;}
        uint32_t SpawnCount()const{return count==0?1:std::min(count,1024u);}
    };
    inline bool ReadParticleBurst(Reader& in,ParticleBurst& out){
        ParticleBurst p;p.id=in.U32();p.longDistance=in.U8()!=0;
        for(auto& x:p.position)x=in.F32();for(auto& x:p.offset)x=in.F32();
        p.speed=in.F32();p.count=in.U32();
        if(p.id>41||p.count>0x7fffffff||!std::isfinite(p.speed)||std::abs(p.speed)>10000)return false;
        for(auto x:p.position)if(!std::isfinite(x)||std::abs(x)>33554432)return false;
        for(auto x:p.offset)if(!std::isfinite(x)||std::abs(x)>10000)return false;
        for(size_t i=0;i<p.ExtraCount();++i)p.extra[i]=in.Var();
        if(!in.ok||in.Remaining())return false;out=p;return true;
    }
    struct SignUpdate {
        int x=0,y=0,z=0;
        std::array<std::string,4> lines;
    };
    inline bool ReadSignUpdate(Reader& in,SignUpdate& out){
        SignUpdate s;in.Position(s.x,s.y,s.z);for(auto& line:s.lines)line=in.String();
        if(!in.ok||in.Remaining()||s.y<0||s.y>=256)return false;
        out=std::move(s);return true;
    }
    inline std::optional<Writer> SignEditPacket(int x,int y,int z,std::string_view text){
        if(y<0||y>=256||x< -33554432||x>=33554432||z< -33554432||z>=33554432)return std::nullopt;
        Writer p;p.Position(x,y,z);
        for(int i=0;i<4;++i){
            auto end=text.find('\n');auto line=text.substr(0,end);
            if(line.size()>384)return std::nullopt;
            auto json=json::Value::MakeObject();json.Set("text",json::Value(std::string(line)));
            auto encoded=json.Dump();if(encoded.size()>1536)return std::nullopt;p.String(encoded);
            text=end==std::string_view::npos?std::string_view{}:text.substr(end+1);
        }
        return p;
    }
}
