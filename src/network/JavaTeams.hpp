#pragma once
#include "network/JavaProtocol.hpp"
#include <map>
#include <set>

namespace perlin::java {
    struct TeamUpdate {
        std::string id, display, prefix, suffix, visibility;
        uint8_t mode=0, flags=0;
        int color=-1;
        std::vector<std::string> members;
    };
    inline bool ReadTeam(Reader& r,TeamUpdate& out) {
        TeamUpdate t;
        t.id=r.String(64);t.mode=r.U8();
        if(!r.ok||t.id.empty()||t.mode>4)return false;
        if(t.mode==0||t.mode==2){
            t.display=r.String(128);t.prefix=r.String(64);t.suffix=r.String(64);
            t.flags=r.U8();t.visibility=r.String(128);t.color=static_cast<int8_t>(r.U8());
            if(!r.ok||t.color< -1||t.color>15)return false;
        }
        if(t.mode==0||t.mode==3||t.mode==4){
            const uint32_t count=r.Var();
            if(!r.ok||count>16384||count>r.Remaining())return false;
            t.members.reserve(count);
            for(uint32_t i=0;i<count;i++)t.members.push_back(r.String(160));
        }
        if(!r.ok||r.Remaining())return false;
        out=std::move(t);return true;
    }
    struct TeamBook {
        std::map<std::string,TeamUpdate> teams;
        std::map<std::string,std::string> membership;
        void Clear(){teams.clear();membership.clear();}
        void Apply(const TeamUpdate& t){
            if(t.mode==0||t.mode==1){
                std::erase_if(membership,[&](const auto& entry){return entry.second==t.id;});
                teams.erase(t.id);
                if(t.mode==1)return;
            }
            if(t.mode==0||t.mode==2){
                auto data=t;data.members.clear();teams[t.id]=std::move(data);
            }
            if(t.mode==0||t.mode==3){
                if(!teams.contains(t.id))return;
                for(const auto& m:t.members)membership[m]=t.id;
            }else if(t.mode==4){
                for(const auto& m:t.members){auto it=membership.find(m);if(it!=membership.end()&&it->second==t.id)membership.erase(it);}
            }
        }
        const TeamUpdate* Find(const std::string& member)const {
            auto m=membership.find(member);if(m==membership.end())return nullptr;
            auto t=teams.find(m->second);return t==teams.end()?nullptr:&t->second;
        }
        std::string Format(const std::string& name)const {
            if(const auto* t=Find(name))return t->prefix+name+t->suffix;
            return name;
        }
    };
}
