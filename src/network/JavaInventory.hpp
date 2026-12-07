#pragma once
#include "network/JavaSlot.hpp"
#include <array>
#include <optional>
#include <string>
#include <vector>

namespace perlin::java {
    inline bool Empty(const Slot& s) { return s.id < 0 || s.count <= 0; }
    inline void WriteSlot(Writer& out,const Slot& s) {
        if(Empty(s)) {out.U16(0xffff);return;}
        out.U16(static_cast<uint16_t>(s.id));out.U8(static_cast<uint8_t>(s.count));out.U16(static_cast<uint16_t>(s.damage));
        if(s.encoded.size()>5)out.Raw(std::span<const uint8_t>(s.encoded).subspan(5));else out.U8(0);
    }
    inline bool SameStack(const Slot& a,const Slot& b) {
        if(Empty(a)||Empty(b)||a.id!=b.id||a.damage!=b.damage)return false;
        auto nbt=[](const Slot& s){return s.encoded.size()>5?std::span<const uint8_t>(s.encoded).subspan(5):std::span<const uint8_t>{};};
        const auto x=nbt(a),y=nbt(b);
        if(x.size()<=1&&y.size()<=1)return true;
        return std::ranges::equal(x,y);
    }
    inline void Count(Slot& s,int count) {
        if(count<=0)s={};else {s.count=count;if(s.encoded.size()>2)s.encoded[2]=static_cast<uint8_t>(count);}
    }
    inline int ArmorSlot(int id) {
        if(id>=298&&id<=317)return 5+(id-298)%4;
        if(id==86||id==397)return 5;
        return -1;
    }
    inline int StackLimit(int id) {
        if((id>=256&&id<=259)||(id>=267&&id<=279)||(id>=283&&id<=286)||(id>=290&&id<=294)||(id>=298&&id<=317)||
            (id>=2256&&id<=2267))return 1;
        switch(id) {
        case 261:case 282:case 326:case 327:case 328:case 329:case 333:case 335:case 342:case 343:case 346:
        case 354:case 355:case 359:case 373:case 386:case 398:case 403:case 407:case 408:case 413:
        case 417:case 418:case 419:case 422:return 1;
        case 323:case 325:case 332:case 344:case 368:case 387:case 416:case 425:return 16;
        default:return 64;
        }
    }
    enum class WindowKind { Player, Chest, Workbench, Furnace, Hopper, Dispenser, Brewing, Other };
    struct WindowSpec {
        WindowKind kind=WindowKind::Other;
        int slots=0;
    };
    inline std::optional<WindowSpec> DescribeWindow(std::string_view type,int advertised) {
        if(type=="minecraft:crafting_table")return WindowSpec{WindowKind::Workbench,10};
        if(type=="minecraft:furnace")return WindowSpec{WindowKind::Furnace,3};
        if(type=="minecraft:hopper")return WindowSpec{WindowKind::Hopper,5};
        if(type=="minecraft:dispenser"||type=="minecraft:dropper")return WindowSpec{WindowKind::Dispenser,9};
        if(type=="minecraft:brewing_stand")return WindowSpec{WindowKind::Brewing,4};
        if(type=="minecraft:anvil"||type=="minecraft:villager")return WindowSpec{WindowKind::Other,3};
        if(type=="minecraft:enchanting_table")return WindowSpec{WindowKind::Other,2};
        if(type=="minecraft:beacon")return WindowSpec{WindowKind::Other,1};
        if(advertised<1||advertised>54)return std::nullopt;
        return WindowSpec{WindowKind::Chest,advertised};
    }
    // Protocol 47 player window: output, 2x2 craft, armor, main, hotbar.
    // Other windows append the same 27 main and 9 hotbar slots after their own slots.
    struct Inventory {
        std::array<Slot,45> player{};
        std::vector<Slot> container;
        Slot cursor;
        WindowKind kind=WindowKind::Player;
        uint8_t window=0;
        uint16_t action=0;
        int property[4]{};
        int dragType=-1;
        std::vector<int> dragSlots;
        void Open(uint8_t id,WindowSpec spec) {
            window=id;kind=spec.kind;container.assign(spec.slots,{});cursor={};action=0;
            std::fill(std::begin(property),std::end(property),0);
            dragType=-1;dragSlots.clear();
        }
        void Close() {Open(0,{WindowKind::Player,0});}
        int Size() const {return window?static_cast<int>(container.size())+36:45;}
        int PlayerWire(int slot) const {
            if(slot<0||slot>=45)return -1;
            if(!window)return slot;
            return slot>=9?static_cast<int>(container.size())+slot-9:-1;
        }
        Slot* At(int slot) {
            if(slot<0||slot>=Size())return nullptr;
            if(!window)return &player[slot];
            if(slot<static_cast<int>(container.size()))return &container[slot];
            return &player[slot-static_cast<int>(container.size())+9];
        }
        const Slot* At(int slot) const {return const_cast<Inventory*>(this)->At(slot);}
        bool Set(int id,int slot,Slot value) {
            if(id==-1&&slot==-1){cursor=std::move(value);return true;}
            if(id==-2){ // direct player inventory indices (hotbar first; armor boots first)
                if(slot>=0&&slot<9)slot+=36;else if(slot>=36&&slot<40)slot=44-slot;
                else if(slot<9||slot>=36)return false;
                id=0;
            }
            if(id==0&&slot>=0&&slot<45){player[slot]=std::move(value);return true;}
            if(id!=window||!window)return false;
            if(auto* s=At(slot)){*s=std::move(value);return true;}return false;
        }
        bool SetAll(int id,std::vector<Slot> slots) {
            if(id==0){if(slots.size()!=player.size())return false;std::move(slots.begin(),slots.end(),player.begin());return true;}
            if(id!=window||!window||slots.size()!=static_cast<size_t>(Size()))return false;
            for(size_t i=0;i<slots.size();++i)*At(static_cast<int>(i))=std::move(slots[i]);
            return true;
        }
        bool Output(int slot) const {return (!window&&slot==0)||(kind==WindowKind::Workbench&&slot==0)||(kind==WindowKind::Furnace&&slot==2);}
        bool Allows(int slot,const Slot& stack) const {
            if(Output(slot))return false;
            if(!window&&slot>=5&&slot<=8)return ArmorSlot(stack.id)==slot;
            // Server validates specialized machine slots; avoid inventing their recipes.
            if(kind==WindowKind::Furnace&&slot==1){
                return stack.id==263||stack.id==173||stack.id==327||stack.id==280||stack.id==369||stack.id==5||stack.id==17||stack.id==162||stack.id==6||stack.id==85||stack.id==53||stack.id==58||stack.id==47;
            }
            if(kind==WindowKind::Brewing&&slot<3)return stack.id==373||stack.id==374;
            return true;
        }
        int Capacity(int slot,const Slot& stack) const {
            if(!window&&slot>=5&&slot<=8)return 1;
            if(kind==WindowKind::Brewing&&slot<3)return 1;
            return StackLimit(stack.id);
        }
        bool Merge(Slot& src,int first,int last,bool reverse) {
            bool changed=false;
            for(int pass=0;pass<2;++pass)for(int i=0;i<last-first&&!Empty(src);++i){
                int at=reverse?last-1-i:first+i;auto* dst=At(at);
                if(!dst||dst==&src||!Allows(at,src))continue;
                if(pass==0&&!SameStack(src,*dst))continue;
                if(pass==1&&!Empty(*dst))continue;
                int count=std::min(src.count,Capacity(at,src)-(Empty(*dst)?0:dst->count));
                if(count<=0)continue;
                if(Empty(*dst)){*dst=src;Count(*dst,count);}else Count(*dst,dst->count+count);
                Count(src,src.count-count);changed=true;
            }
            return changed;
        }
        // The returned stack is the value returned by the legacy slotClick operation,
        // not the post-click slot or cursor. The server compares this on confirmation.
        Slot Click(int slot,int button,int mode) {
            if(mode==5) {
                const int stage=button&3,type=(button>>2)&3;
                if(stage==0) {dragSlots.clear();dragType=!Empty(cursor)&&type<=1?type:-1;return {};}
                if(dragType<0||type!=dragType||Empty(cursor)) {dragType=-1;dragSlots.clear();return {};}
                if(stage==1) {
                    auto* target=At(slot);
                    if(target&&Allows(slot,cursor)&&(Empty(*target)||SameStack(*target,cursor))&&
                       (Empty(*target)||target->count<Capacity(slot,cursor))&&
                       cursor.count>static_cast<int>(dragSlots.size())&&std::ranges::find(dragSlots,slot)==dragSlots.end())dragSlots.push_back(slot);
                }else if(stage==2) {
                    if(!dragSlots.empty()) {
                        const int each=dragType==1?1:cursor.count/static_cast<int>(dragSlots.size());
                        for(int addr:dragSlots) {
                            auto* target=At(addr);
                            if(!target||!Allows(addr,cursor)||(!Empty(*target)&&!SameStack(*target,cursor)))continue;
                            int existing=Empty(*target)?0:target->count;
                            int count=std::max(0,std::min({each,cursor.count,Capacity(addr,cursor)-existing}));
                            if(count){if(Empty(*target))*target=cursor;Count(*target,existing+count);Count(cursor,cursor.count-count);}
                        }
                    }
                    dragType=-1;dragSlots.clear();
                }else {dragType=-1;dragSlots.clear();}
                return {};
            }
            dragType=-1;dragSlots.clear();
            if(mode==0&&slot==-999){if(!Empty(cursor))Count(cursor,button?cursor.count-1:0);return {};}
            Slot* s=At(slot);if(!s)return {};
            const Slot before=*s;
            if(mode==0){
                if(button!=0&&button!=1)return {};
                if(Empty(cursor)&&!Empty(*s)){int n=button?(s->count+1)/2:s->count;cursor=*s;Count(cursor,n);Count(*s,s->count-n);}
                else if(!Empty(cursor)&&Allows(slot,cursor)){
                    if(Empty(*s)){int n=std::min(button?1:cursor.count,Capacity(slot,cursor));*s=cursor;Count(*s,n);Count(cursor,cursor.count-n);}
                    else if(SameStack(*s,cursor)){int n=std::max(0,std::min(button?1:cursor.count,Capacity(slot,cursor)-s->count));Count(*s,s->count+n);Count(cursor,cursor.count-n);}
                    else if(cursor.count<=Capacity(slot,cursor))std::swap(*s,cursor);
                }else if(Output(slot)&&SameStack(*s,cursor)&&s->count+cursor.count<=StackLimit(cursor.id)){Count(cursor,cursor.count+s->count);*s={};}
                return before;
            }
            if(mode==1&&!Empty(*s)){
                bool moved=false;
                if(window){const int n=static_cast<int>(container.size());
                    if(slot<n)moved=Merge(*s,n,n+36,true);
                    else if(kind==WindowKind::Workbench)moved=slot<n+27?Merge(*s,n+27,n+36,false):Merge(*s,n,n+27,false);
                    else if(kind==WindowKind::Furnace){
                        if(Allows(1,*s))moved=Merge(*s,1,2,false);
                        else moved=Merge(*s,0,1,false);
                        if(!moved)moved=slot<n+27?Merge(*s,n+27,n+36,false):Merge(*s,n,n+27,false);
                    }else moved=Merge(*s,0,n,false);
                }else if(slot<9)moved=Merge(*s,9,45,slot==0);
                else {const int armor=ArmorSlot(s->id);if(armor>=5&&Empty(player[armor]))moved=Merge(*s,armor,armor+1,false);
                    if(!moved)moved=slot<36?Merge(*s,36,45,false):Merge(*s,9,36,false);
                }
                return moved?before:Slot{};
            }
            if(mode==2&&button>=0&&button<9){auto* hot=At(PlayerWire(36+button));if(hot&&hot!=s&&!Output(slot)&&(Empty(*hot)||(Allows(slot,*hot)&&hot->count<=Capacity(slot,*hot))))std::swap(*hot,*s);}
            else if(mode==4&&Empty(cursor)&&!Empty(*s))Count(*s,button?0:s->count-1);
            else if(mode==3&&Empty(cursor)&&!Empty(*s)){cursor=*s;Count(cursor,StackLimit(cursor.id));}
            return {};
        }
        Writer ClickPacket(int slot,int button,int mode,const Slot& clicked,uint16_t number) const {
            Writer p;p.U8(window);p.U16(static_cast<uint16_t>(slot));p.U8(static_cast<uint8_t>(button));p.U16(number);p.U8(static_cast<uint8_t>(mode));WriteSlot(p,clicked);return p;
        }
    };
}
