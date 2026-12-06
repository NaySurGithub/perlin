#pragma once
#include "network/JavaProtocol.hpp"
#include <array>
namespace perlin::java {
    struct PositionLook {
        std::array<double,3> position{};
        float yaw=0,pitch=0;
        uint8_t relative=0;
    };
    inline bool ReadPositionLook(Reader& in,const PositionLook& previous,PositionLook& result) {
        for(auto& c:result.position)c=in.F64();
        result.yaw=in.F32();result.pitch=in.F32();result.relative=in.U8();
        if(!in.ok||in.Remaining()||(result.relative&~31))return false;
        for(size_t i=0;i<3;++i){
            if(result.relative&(1u<<i))result.position[i]+=previous.position[i];
            if(!std::isfinite(result.position[i])||std::abs(result.position[i])>=33554432.0)return false;
        }
        if(result.relative&8)result.yaw+=previous.yaw;
        if(result.relative&16)result.pitch+=previous.pitch;
        return std::isfinite(result.yaw)&&std::isfinite(result.pitch);
    }
    struct MovementEncoder {
        PositionLook last;
        int positionTicks=0;
        bool known=false;
        void Reset(const PositionLook& p) {last=p;known=true;positionTicks=0;}
        uint32_t Encode(const PositionLook& p,bool ground,Writer& out) {
            double distance=0;
            for(size_t i=0;i<3;i++){const double d=p.position[i]-last.position[i];distance+=d*d;}
            const bool moved=!known||distance>0.0009||positionTicks>=20;
            const bool looked=!known||last.yaw!=p.yaw||last.pitch!=p.pitch;
            if(moved){for(auto c:p.position)out.F64(c);last.position=p.position;positionTicks=0;}
            if(looked){out.F32(p.yaw);out.F32(p.pitch);last.yaw=p.yaw;last.pitch=p.pitch;}
            out.U8(ground?1:0);++positionTicks;known=true;
            return moved?(looked?0x06:0x04):(looked?0x05:0x03);
        }
    };
}
