#pragma once
#include "network/JavaSlot.hpp"
#include <array>
namespace perlin::java {
    struct Metadata {
        uint8_t index=0,type=0;
        int32_t integer=0;
        float real=0;
        std::string text;
        Slot item;
        std::array<int32_t,3> position{};
        std::array<float,3> rotation{};
    };
    inline bool ReadMetadata(Reader& in,std::vector<Metadata>& out) {
        out.clear();
        for(unsigned n=0;n<=32;n++) {
            const auto header=in.U8();if(!in.ok)return false;
            if(header==127)return true;
            if(n==32)return false;
            Metadata m;m.index=header&31;m.type=header>>5;
            switch(m.type){
                case 0:m.integer=static_cast<int8_t>(in.U8());break;
                case 1:m.integer=static_cast<int16_t>(in.U16());break;
                case 2:m.integer=static_cast<int32_t>(in.U32());break;
                case 3:m.real=in.F32();if(!std::isfinite(m.real))return false;break;
                case 4:m.text=in.String();break;
                case 5:if(!ReadSlot(in,m.item))return false;break;
                case 6:for(auto& p:m.position)p=static_cast<int32_t>(in.U32());break;
                case 7:for(auto& p:m.rotation){p=in.F32();if(!std::isfinite(p))return false;}break;
            }
            if(!in.ok)return false;out.push_back(std::move(m));
        }
        return false;
    }
    inline double AttributeValue(double base,const std::array<double,3>& additive,double multiplier) {
        const double adjusted=base+additive[0];
        return (adjusted+adjusted*additive[1])*multiplier;
    }
}
