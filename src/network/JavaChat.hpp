#pragma once
#include "util/JsonValue.hpp"
#include <array>
#include <string_view>
#include <vector>
#include <algorithm>

namespace perlin::java {
    struct ChatStyle {
        char color='f';
        bool obfuscated=false,bold=false,strike=false,underline=false,italic=false;
        bool operator==(const ChatStyle&)const=default;
    };
    inline void Code(std::string& out,char c){out+="\xc2\xa7";out+=c;}
    inline void WriteStyle(std::string& out,const ChatStyle& s){
        Code(out,s.color);
        if(s.obfuscated)Code(out,'k');if(s.bold)Code(out,'l');if(s.strike)Code(out,'m');
        if(s.underline)Code(out,'n');if(s.italic)Code(out,'o');
    }
    inline ChatStyle Style(const json::Value& v,ChatStyle s){
        if(const auto* c=v.Find("color");c&&c->IsString()){
            static constexpr std::string_view colors[]={"black","dark_blue","dark_green","dark_aqua","dark_red","dark_purple","gold","gray","dark_gray","blue","green","aqua","red","light_purple","yellow","white"};
            if(c->string=="reset")s={};
            else for(size_t i=0;i<std::size(colors);i++)if(c->string==colors[i])s.color="0123456789abcdef"[i];
        }
        if(auto* p=v.Find("obfuscated"))s.obfuscated=p->BoolOr(s.obfuscated);
        if(auto* p=v.Find("bold"))s.bold=p->BoolOr(s.bold);
        if(auto* p=v.Find("strikethrough"))s.strike=p->BoolOr(s.strike);
        if(auto* p=v.Find("underlined"))s.underline=p->BoolOr(s.underline);
        if(auto* p=v.Find("italic"))s.italic=p->BoolOr(s.italic);
        return s;
    }
    struct ChatAction { size_t begin=0,end=0;std::string command; };
    struct RichChat { std::string text;std::vector<ChatAction> actions; };
    inline std::string ClickAction(const json::Value& v,std::string inherited){
        const auto* click=v.Find("clickEvent");if(!click)return inherited;
        const auto* kind=click->Find("action"),*value=click->Find("value");
        if(!kind||!value||!kind->IsString()||!value->IsString())return inherited;
        const auto& s=value->string;
        if(s.empty()||s.size()>4096||std::ranges::any_of(s,[](unsigned char c){return c<32||c==127;}))return {};
        if(kind->string=="open_url"&&(s.starts_with("https://")||s.starts_with("http://"))&&!s.contains(' '))return "url:"+s;
        if(kind->string=="run_command"&&s.starts_with('/')&&s.size()<=100)return "java:run:"+s;
        if(kind->string=="suggest_command"&&s.size()<=100)return "java:suggest:"+s;
        // Do not execute local file actions or unsupported component events.
        return {};
    }
    inline void AppendChat(const json::Value& v,ChatStyle inherited,ChatStyle& written,std::string& out,int depth=0,
                           std::vector<ChatAction>* actions=nullptr,std::string action={}){
        if(depth>32||out.size()>65536)return;
        auto literal=[&](std::string_view value,ChatStyle style){
            if(value.empty())return;
            if(style!=written){WriteStyle(out,style);written=style;}
            const size_t begin=out.size();out+=value;
            if(actions&&!action.empty()&&actions->size()<4096){
                if(!actions->empty()&&actions->back().end==begin&&actions->back().command==action)actions->back().end=out.size();
                else actions->push_back({begin,out.size(),action});
            }
            // Legacy formatting inside a literal can change the active style.
            if(value.find("\xc2\xa7")!=std::string_view::npos){WriteStyle(out,style);written=style;}
        };
        if(v.IsString()){literal(v.string,inherited);return;}
        if(v.IsArray()){
            if(v.array.empty())return;
            auto parent=Style(v.array.front(),inherited);
            const auto parentAction=ClickAction(v.array.front(),action);
            for(const auto& x:v.array)AppendChat(x,parent,written,out,depth+1,actions,parentAction);
            return;
        }
        if(!v.IsObject())return;
        const auto style=Style(v,inherited);
        action=ClickAction(v,std::move(action));
        if(auto* text=v.Find("text");text&&text->IsString())literal(text->string,style);
        if(auto* translate=v.Find("translate");translate&&translate->IsString()){
            const auto* args=v.Find("with");
            const auto arg=[&](size_t i){if(args&&args->IsArray()&&i<args->array.size())AppendChat(args->array[i],style,written,out,depth+1,actions,action);};
            if(translate->string=="chat.type.text"){literal("<",style);arg(0);literal("> ",style);arg(1);}
            else if(translate->string=="chat.type.announcement"){literal("[",style);arg(0);literal("] ",style);arg(1);}
            else if(translate->string=="multiplayer.player.joined"){arg(0);literal(" joined the game",style);}
            else if(translate->string=="multiplayer.player.left"){arg(0);literal(" left the game",style);}
            else {literal(translate->string,style);if(args&&args->IsArray())for(size_t i=0;i<args->array.size();i++){literal(" ",style);arg(i);}}
        }
        if(auto* extra=v.Find("extra");extra&&extra->IsArray())for(const auto& x:extra->array)AppendChat(x,style,written,out,depth+1,actions,action);
    }
    inline RichChat ReadRichChat(std::string_view raw){
        json::Value value;std::string error;RichChat result;
        if(!json::Value::Parse(raw,value,error)){result.text=raw;return result;}
        ChatStyle active;AppendChat(value,{},active,result.text,0,&result.actions);return result;
    }
    inline std::string ChatText(std::string_view raw){
        json::Value value;std::string error;
        if(!json::Value::Parse(raw,value,error))return std::string(raw);
        std::string result;ChatStyle active;AppendChat(value,{},active,result);
        return result;
    }
}
