#include "client/systems/multiplayer/JavaSkins.hpp"
#include "client/systems/resources/TextureLoader.hpp"
#include "client/systems/resources/SkinLoader.hpp"
#include "network/Http.hpp"
namespace perlin::java {
    std::shared_ptr<const entity::SkinData> DownloadTextures(const Textures& textures){
        auto data=std::make_shared<entity::SkinData>();data->skinId="java:"+textures.skin;data->slim=textures.slim;
        auto load=[](const std::string& path,bool cape,Texture& image){
            if(path.empty()||TexturePath("https://textures.minecraft.net"+path)!=path)return false;
            const auto response=http::Request("textures.minecraft.net",443,true,"GET",path,{}, {},{},8);
            if(response.status!=200||!ValidTexturePng(response.body,cape))return false;
            return LoadTextureMemory(reinterpret_cast<const unsigned char*>(response.body.data()),response.body.size(),image);
        };
        Texture skin,cape;
        if(load(textures.skin,false,skin)){
            if(skin.height==32){
                if(!UpgradeLegacySkinTexture(skin))return data;
                data->legacyUpgraded=true;data->slim=false;
                bool opaqueHat=true;for(int y=0;y<16;y++)for(int x=32;x<64;x++)if(skin.pixels[(y*64+x)*4+3]<128)opaqueHat=false;
                if(opaqueHat)for(int y=0;y<16;y++)for(int x=32;x<64;x++)skin.pixels[(y*64+x)*4+3]=0;
            }
            // The base head and body must be opaque, while the outer layer remains transparent.
            const auto opaque=[&](int x0,int y0,int x1,int y1){for(int y=y0;y<y1;y++)for(int x=x0;x<x1;x++)skin.pixels[(y*64+x)*4+3]=255;};
            opaque(0,0,32,16);opaque(0,16,64,32);opaque(16,48,48,64);
            data->skinWidth=skin.width;data->skinHeight=skin.height;data->skinRgba=std::move(skin.pixels);
        }
        if(load(textures.cape,true,cape)){data->capeWidth=cape.width;data->capeHeight=cape.height;data->capeRgba=std::move(cape.pixels);}
        return data;
    }
}
