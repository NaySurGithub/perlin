#include "client/systems/multiplayer/GameSession.hpp"
#include "network/JavaChunks.hpp"
#include "client/systems/multiplayer/JavaSkins.hpp"
#include "network/JavaChat.hpp"
#include "network/JavaLegacyText.hpp"
#include "network/JavaEntityMetadata.hpp"
#include "network/JavaLegacyBlocks.hpp"
#include "network/JavaTarget.hpp"
#include "network/JavaWorldEvents.hpp"
#include "network/JavaWire.hpp"
#include "util/JsonValue.hpp"
#include "util/Log.hpp"
#include "world/level/block/BlockPalette.hpp"
#include <random>

namespace perlin {
    namespace {
        std::string Chat(std::string_view raw) { return java::ChatText(raw); }
        float Angle(uint8_t b){return float(b)*360.0f/256.0f;}
        uint64_t NextJavaWorld(){static std::atomic<uint64_t> serial{1ull<<62};return ++serial;}
        int Dimension(int d){return d==-1?1:d==1?2:0;}
        bool SaneColumn(int x,int z){return x>=-1875000&&x<=1875000&&z>=-1875000&&z<=1875000;}
        std::string MobType(int id){
            switch(id){case 30:return "minecraft:armor_stand";case 53:return "minecraft:giant";case 63:return "minecraft:ender_dragon";case 64:return "minecraft:wither";case 50:return "minecraft:creeper";case 51:return "minecraft:skeleton";case 52:return "minecraft:spider";
            case 54:return "minecraft:zombie";case 55:return "minecraft:slime";case 56:return "minecraft:ghast";
            case 57:return "minecraft:zombie_pigman";case 58:return "minecraft:enderman";case 59:return "minecraft:cave_spider";
            case 60:return "minecraft:silverfish";case 61:return "minecraft:blaze";case 62:return "minecraft:magma_cube";
            case 65:return "minecraft:bat";case 66:return "minecraft:witch";case 67:return "minecraft:endermite";case 68:return "minecraft:guardian";
            case 90:return "minecraft:pig";case 91:return "minecraft:sheep";case 92:return "minecraft:cow";case 93:return "minecraft:chicken";
            case 94:return "minecraft:squid";case 95:return "minecraft:wolf";case 96:return "minecraft:mooshroom";case 97:return "minecraft:snow_golem";
            case 98:return "minecraft:ocelot";case 99:return "minecraft:iron_golem";case 100:return "minecraft:horse";case 101:return "minecraft:rabbit";
            case 120:return "minecraft:villager";default:return {};}
        }
        std::string ObjectType(int id){switch(id){
            case 1:return "minecraft:boat";case 2:return "minecraft:item";case 10:return "minecraft:minecart";
            case 50:return "minecraft:tnt";case 51:return "minecraft:ender_crystal";case 60:return "minecraft:arrow";
            case 61:return "minecraft:snowball";case 62:return "minecraft:egg";case 63:return "minecraft:fireball";
            case 64:return "minecraft:small_fireball";case 65:return "minecraft:ender_pearl";case 66:return "minecraft:wither_skull";
            case 70:return "minecraft:falling_block";case 71:return "minecraft:item_frame";case 72:return "minecraft:eye_of_ender_signal";
            case 73:return "minecraft:splash_potion";case 75:return "minecraft:xp_bottle";case 76:return "minecraft:fireworks_rocket";
            case 77:return "minecraft:leash_knot";case 78:return "minecraft:armor_stand";case 90:return "minecraft:fishing_hook";default:return {};}}
        glm::dvec3 EntityPosition(java::Reader& in){double x=static_cast<int32_t>(in.U32())/32.0,y=static_cast<int32_t>(in.U32())/32.0,z=static_cast<int32_t>(in.U32())/32.0;return {x,y,z};}
        glm::dvec3 EntityVelocity(java::Reader& in){double x=java::WireVelocity(in.U16()),y=java::WireVelocity(in.U16()),z=java::WireVelocity(in.U16());return {x,y,z};}
        std::string HexUuid(std::span<const uint8_t> b) {
            static constexpr char hex[]="0123456789abcdef";std::string s;
            for(size_t i=0;i<b.size();i++){if(i==4||i==6||i==8||i==10)s+='-';s+=hex[b[i]>>4];s+=hex[b[i]&15];}return s;
        }
    }
    bool GameSession::ConnectJava(const std::string& host,uint16_t port){
        if(Cancelled())return false;
        if(!javaAuthorize&&!java::Loopback(host)){FailConnect("Select a verified Java Account before joining a remote Java server. Offline accounts are for local testing.");return false;}
        javaConnection=std::make_unique<java::Connection>();
        serverAddress=host+":"+std::to_string(port);lastHost=host;lastPort=port;gameVersion="1.8.9";serverProtocol=java::kProtocol;
        grantedRadius=chunkRadius;javaJoined=false;javaSkyLight=true;javaWireDimension=0;ResetJavaPlayExtras(true);
        javaSkinRequests.clear();javaSkinQueue.clear();javaSkinCache.clear();
        {std::lock_guard lock(crackMutex);crackStates.clear();}
        {std::lock_guard lock(tabMutex);tabPlayers.clear();javaTabHeader.clear();javaTabFooter.clear();}
        {std::lock_guard lock(attrMutex);javaMovementAttribute={};}javaSprintState=-1;javaBlocksKnown.fill(false);javaCreativeSnapshot={};javaCommandMinecarts.clear();javaAppearanceCache.clear();javaMovement={};javaPosition={};javaSentSprint=javaSentSneak=false;javaSentHeldSlot=0;javaSentViewDistance=-1;javaInvulnerable=false;ridingUid=0;{std::lock_guard lock(worldExtraMutex);javaLookBlock.reset();}javaScoreIds.clear();javaTeamWarningAt={};{std::lock_guard lock(serverUiMutex);javaTeams.Clear();javaDisplayObjectives={};objectives.clear();scoreValues.clear();sidebarObjective.clear();scoreboardCache.Invalidate();}{std::lock_guard lock(statusMutex);javaInventory={};javaSlotViewCache={};ResetJavaWindowLocked();javaServerClosed=false;}blockPalette.SetSequential(false);
        state=State::Connecting;
        Log("java", "connecting to {} (protocol 47)",serverAddress);
        if(!javaConnection->Open(host,port,playerName,javaAuthorize)){
            FailConnect(javaConnection->Error().empty()?"Invalid Java address or username":javaConnection->Error());return false;
        }
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(60);
        while(!Cancelled()&&state!=State::InGame&&state!=State::Failed){
            Update();
            if(std::chrono::steady_clock::now()>deadline){FailConnect("Java world login timed out");break;}
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return !Cancelled()&&state==State::InGame;
    }
    void GameSession::UpdateJava(){
        if(!javaConnection||state==State::Disconnected||state==State::Failed)return;
        javaConnection->Poll([this](uint32_t id,java::Reader& p){return HandleJavaPacket(id,p);});
        if(javaConnection->GetState()==java::Connection::State::Play){JavaInventoryPump();PumpJavaSkins();}
        const auto now=std::chrono::steady_clock::now();
        for(auto it=javaLightning.begin();it!=javaLightning.end();){if(now>=it->second){entities.RemoveRuntime(it->first);it=javaLightning.erase(it);}else ++it;}
        txPackets=javaConnection->TxPackets();txBytes=javaConnection->TxBytes();rxBytes=javaConnection->RxBytes();diagPackets=javaConnection->RxPackets();
        if(javaConnection->GetState()==java::Connection::State::Failed){
            auto reason=Chat(javaConnection->Error());SetDisconnectInfo(-1,reason,true);FailConnect(reason);Log("java", "{}",reason);
        }
    }
    void GameSession::ResetJavaPlayExtras(bool newConnection){
        javaCameraEntity=0;SetJavaSleeping(runtimeId,false);
        for(const auto& [eid,at]:javaLightning)entities.RemoveRuntime(eid);javaLightning.clear();
        std::lock_guard lock(worldExtraMutex);javaBorder={};javaCombat={};javaCompletion.reset();javaCompletionPending.reset();
        if(newConnection){javaPlugins={};javaStatistics.clear();maps.clear();}
    }
    void GameSession::SetJavaSleeping(uint64_t eid,bool asleep){
        if(eid==runtimeId){std::lock_guard lock(attrMutex);const auto flag=proto::FlagsMetadataFlags2::Sleeping;
            if(asleep)ownFlagWords[1]|=flag;else ownFlagWords[1]&=~static_cast<uint64_t>(flag);
            ownFlagWordsKnown[1]=true;}
        entities.SetSleeping(eid,asleep,true);
    }
    bool GameSession::SendStopSleeping(){
        if(!javaMode)return SendPlayerAction(6,0,0,0,0);
        java::Writer p;p.Var(static_cast<uint32_t>(runtimeId));p.Var(2);p.Var(0);return SendJava(0x0b,p);
    }
    bool GameSession::RequestJavaCompletion(const std::string& text){
        if(!javaMode||!Initialized()||text.empty()||text.size()>1024)return false;
        {std::lock_guard lock(worldExtraMutex);if(javaCompletionPending)return false;
            javaCompletionPending=text;javaCompletion.reset();}
        std::optional<std::array<int,3>> block;{std::lock_guard lock(worldExtraMutex);block=javaLookBlock;}
        java::Writer p;p.String(text);p.U8(block?1:0);if(block)p.Position((*block)[0],(*block)[1],(*block)[2]);
        if(SendJava(0x14,p))return true;
        std::lock_guard lock(worldExtraMutex);javaCompletionPending.reset();return false;
    }
    std::optional<std::pair<std::string,std::vector<std::string>>> GameSession::TakeJavaCompletion(){
        std::lock_guard lock(worldExtraMutex);auto result=std::move(javaCompletion);javaCompletion.reset();return result;
    }
    bool GameSession::RequestJavaStatistics(){return false;}
    namespace {
        std::string SkinCacheKey(const java::Textures& t){return t.skin+"|"+t.cape+(t.slim?"|slim":"|classic");}
    }
    // Called with tabMutex held. Skin results are published on the session thread, not an HTTP worker.
    void GameSession::PublishJavaSkin(const std::string& uuid,const std::shared_ptr<const entity::SkinData>& data){
        if(!data)return;
        for(auto& p:tabPlayers)if(p.uuid==uuid)p.skin=data;
        entities.SetSkin(uuid,data);
        if(uuid==playerUuid&&!javaLocalAppearance&&!data->skinRgba.empty()){LoadedSkin loaded;loaded.skinWidth=data->skinWidth;loaded.skinHeight=data->skinHeight;loaded.skinRgba=data->skinRgba;
            loaded.capeWidth=data->capeWidth;loaded.capeHeight=data->capeHeight;loaded.capeRgba=data->capeRgba;
            loaded.slimArms=data->slim;loaded.skinId=data->skinId;loaded.capeId=data->capeRgba.empty()?"":std::to_string(data->serial);SetSkin(std::move(loaded));}
    }
    void GameSession::QueueJavaSkin(const std::string& uuid,const java::Textures& textures){
        if(uuid.empty())return;
        if(auto old=javaSkinRequests.find(uuid);old!=javaSkinRequests.end()&&old->second==textures){
            if(auto cached=javaSkinCache.find(SkinCacheKey(textures));cached!=javaSkinCache.end())PublishJavaSkin(uuid,cached->second);
            return;
        }
        if(javaSkinRequests.size()>=4096&&!javaSkinRequests.contains(uuid))return;
        javaSkinRequests[uuid]=textures;
        if(auto cached=javaSkinCache.find(SkinCacheKey(textures));cached!=javaSkinCache.end()){PublishJavaSkin(uuid,cached->second);return;}
        auto fallback=std::make_shared<entity::SkinData>();fallback->slim=java::DefaultSlim(uuid);fallback->skinId=fallback->slim?"java:alex":"java:steve";
        PublishJavaSkin(uuid,fallback);
        if(textures.Empty()){if(javaSkinCache.size()<256)javaSkinCache.emplace(SkinCacheKey(textures),fallback);return;}
        std::erase_if(javaSkinQueue,[&](const auto& req){return req.uuid==uuid;});
        if(javaSkinQueue.size()<512){if(uuid==playerUuid)javaSkinQueue.push_front({uuid,textures});else javaSkinQueue.push_back({uuid,textures});}
    }
    void GameSession::PumpJavaSkins(){
        for(auto it=javaSkinJobs.begin();it!=javaSkinJobs.end();){
            if(it->result.wait_for(std::chrono::seconds(0))!=std::future_status::ready){++it;continue;}
            auto result=it->result.get();auto request=std::move(it->request);it=javaSkinJobs.erase(it);
            if(!result)continue;
            std::lock_guard lock(tabMutex);
            auto current=javaSkinRequests.find(request.uuid);if(current==javaSkinRequests.end()||current->second!=request.textures)continue;
            if(javaSkinCache.size()>=256)javaSkinCache.erase(javaSkinCache.begin());
            javaSkinCache[SkinCacheKey(request.textures)]=result;PublishJavaSkin(request.uuid,result);
        }
        while(javaSkinJobs.size()<8&&!javaSkinQueue.empty()){
            auto request=std::move(javaSkinQueue.front());javaSkinQueue.pop_front();
            auto current=javaSkinRequests.find(request.uuid);if(current==javaSkinRequests.end()||current->second!=request.textures)continue;
            if(auto cached=javaSkinCache.find(SkinCacheKey(request.textures));cached!=javaSkinCache.end()){
                std::lock_guard lock(tabMutex);PublishJavaSkin(request.uuid,cached->second);continue;}
            javaSkinJobs.push_back({request,std::async(std::launch::async,[textures=request.textures]{return java::DownloadTextures(textures);})});
        }
    }
    uint16_t GameSession::JavaBlock(uint16_t value){
        if(value==0)return 0;
        if(value>=javaBlocks.size())return JavaBlock(16);
        if(javaBlocksKnown[value])return javaBlocks[value];
        auto& palette=blockPalette;const auto name=java::LegacyBlock(value);
        int32_t hash=palette.FindHashMatching(name,java::LegacyProperties(value));
        if(!hash&&(value>>4)==30)hash=palette.FindHash("minecraft:cobweb","","");
        if(!hash&&(value>>4)==165)hash=palette.FindHash("minecraft:slime_block","","");
        if(!hash&&name=="minecraft:grass_block")hash=palette.FindHash("minecraft:grass","","");
        if(!hash&&name=="minecraft:short_grass")hash=palette.FindHash("minecraft:tallgrass","","");
        if(!hash&&name!="minecraft:air")hash=palette.FindHash("minecraft:stone","","");
        uint16_t local=name=="minecraft:air"?0:palette.Intern(hash);
        javaBlocks[value]=local;javaBlocksKnown[value]=true;return local;
    }
    void GameSession::RefreshJavaAppearance(int x,int y,int z,JavaBlockSnapshotReader& reader){
        const auto raw=reader.Get(x,y,z);
        if(!raw||!java::ContextualBlock(*raw))return;
        const auto key=java::LegacyAppearanceKey(*raw,[&](int dx,int dy,int dz){return reader.Get(x+dx,y+dy,z+dz).value_or(0);});
        auto found=javaAppearanceCache.find(key);
        uint16_t mapped;
        if(found!=javaAppearanceCache.end())mapped=found->second;
        else{
            const auto appearance=java::LegacyAppearance(key);
            auto& palette=blockPalette;auto hash=palette.FindHashMatching(appearance.first,appearance.second);
            mapped=hash?palette.Intern(hash):JavaBlock(*raw);
            if(javaAppearanceCache.size()<16384)javaAppearanceCache.emplace(key,mapped);
        }
        netLevel.SetJavaAppearance(x,y,z,mapped);
    }
    void GameSession::RefreshJavaColumnBorder(int cx,int cz){
        JavaBlockSnapshotReader reader(netLevel);
        // Also refresh already-loaded columns when an adjacent column arrives or unloads.
        for(const auto& side:std::array<std::array<int,4>,4>{{{-1,0,15,-1},{1,0,0,-1},{0,-1,-1,15},{0,1,-1,0}}}){
            const int nx=cx+side[0],nz=cz+side[1];
            auto states=netLevel.JavaStatesSnapshot(nx,nz);if(!states)continue;
            for(int sy=0;sy<16;++sy)if(const auto& section=states->sections[sy]){
                for(int ly=0;ly<16;++ly)for(int i=0;i<16;++i){
                    const int lx=side[2]<0?i:side[2],lz=side[3]<0?i:side[3];
                    if(java::ContextualBlock((*section)[(ly*16+lz)*16+lx]))RefreshJavaAppearance(nx*16+lx,sy*16+ly,nz*16+lz,reader);
                }
            }
        }
    }
    void GameSession::SetJavaWorldBlock(int x,int y,int z,uint16_t state){
        if(y<0||y>=256)return;
        auto previous=netLevel.GetJavaBlock(x,y,z);
        if(previous&&(*previous>>4)!=(state>>4))blockEntities.Remove(x,y,z);
        netLevel.SetJavaBlock(x,y,z,JavaBlock(state),state);
        JavaBlockSnapshotReader reader(netLevel);
        for(int dz=-1;dz<=1;++dz)for(int dx=-1;dx<=1;++dx)RefreshJavaAppearance(x+dx,y,z+dz,reader);
        RefreshJavaAppearance(x,y-1,z,reader);RefreshJavaAppearance(x,y+1,z,reader);
    }
    bool GameSession::JavaColumn(java::Reader& in,int x,int z,uint16_t mask,bool sky,bool full){
        if(!SaneColumn(x,z)||in.Remaining()<java::ColumnBytes(mask,sky,full))return false;
        netLevel.EnsureChunk(x,z,true);
        JavaChunkLight lighting;lighting.sky=sky;JavaChunkStates states;std::vector<std::array<int,3>> contextual;
        const bool ok=java::DecodeColumn(in,mask,sky,full,[&](int y,const auto& cells){
            if(std::ranges::any_of(cells,[](auto state){return state!=0;}))states.sections[y]=std::make_shared<const JavaChunkStates::Section>(cells);
            std::array<uint16_t,4096> mapped{};
            java::ReorderSection(cells,mapped,[&](uint16_t state){return JavaBlock(state);});
            netLevel.SetSubChunk(x,z,y,mapped.data());
            for(int i=0;i<4096;++i)if(java::ContextualBlock(cells[i]))contextual.push_back({x*16+(i&15),y*16+(i>>8),z*16+((i>>4)&15)});
        },[&](auto b){
            auto biome=java::ExpandBiomes(b);
            for(int y=0;y<16;y++)netLevel.SetBiomeSubChunk(x,z,y,biome.data());
        },[&](int y,const auto& light){lighting.sections[y]=std::make_shared<const std::array<uint8_t,4096>>(light);});
        if(ok){if(full&&mask!=0xffff){std::array<uint16_t,4096> air{};for(int y=0;y<16;y++)if(!(mask&(1u<<y)))netLevel.SetSubChunk(x,z,y,air.data());}netLevel.SetJavaStates(x,z,std::move(states),mask,full);
            JavaBlockSnapshotReader reader(netLevel);
            for(const auto& c:contextual)RefreshJavaAppearance(c[0],c[1],c[2],reader);
            // Partial sections can change a door or tall plant crossing a section boundary.
            if(!full)for(int sy=0;sy<16;++sy)if(mask&(1u<<sy)){
                const bool below=sy>0&&!(mask&(1u<<(sy-1)));
                const bool above=sy<15&&!(mask&(1u<<(sy+1)));
                if(!below&&!above)continue;
                for(int lz=0;lz<16;++lz)for(int lx=0;lx<16;++lx){
                    if(below)RefreshJavaAppearance(x*16+lx,sy*16-1,z*16+lz,reader);
                    if(above)RefreshJavaAppearance(x*16+lx,sy*16+16,z*16+lz,reader);
                }
            }
            RefreshJavaColumnBorder(x,z);netLevel.SetJavaLighting(x,z,std::move(lighting),full);netLevel.MarkComplete(x,z);++chunksReceived;}
        return ok;
    }
    // EntityPlayerSP.onUpdate (bew.t_). Riding players send C05 and C0C only. Walking
    // players send sprint then sneak transitions, then (only while they are the camera
    // entity) the C03 family chosen by onUpdateWalkingPlayer. Abilities are sent from
    // onLivingUpdate, which runs before either.
    bool GameSession::SendJavaMove(const movement::MoveInput& input) {
        if(!Initialized()||!movement::ValidMoveInput(input))return false;
        java::PositionLook next;
        next.position=input.javaPosition.value_or(std::array<double,3>{input.position[0],input.position[1],input.position[2]});
        for(auto c:next.position)if(!std::isfinite(c)||std::abs(c)>=33554432.0)return false;
        next.yaw=input.yaw;next.pitch=input.pitch;
        const auto has=[&](uint32_t flag){return std::ranges::find(input.flags,flag)!=input.flags.end();};
        if(has(InputFlag::StartFlying)||has(InputFlag::StopFlying)){
            const bool fly=has(InputFlag::StartFlying)&&mayFly;
            isFlying=fly;
            java::Writer p;p.U8((javaInvulnerable?1:0)|(isFlying?2:0)|(mayFly?4:0)|(instabuild?8:0));p.F32(flySpeed);p.F32(walkSpeed);
            if(!SendJava(0x13,p))return false;++abilitiesSeq;
        }
        // The client's own position is what relative S08 teleports are added to.
        javaPosition=next.position;SetPose(input.position[0],input.position[1],input.position[2],input.yaw,input.pitch);pose.onGround=input.onGround;
        if(input.javaRiding){
            java::Writer look;java::WriteLook(look,next.yaw,next.pitch,input.onGround);
            if(!SendJava(0x05,look))return false;
            java::Writer steer;java::WriteSteer(steer,input.javaStrafe,input.javaForward,input.javaJump,input.javaSneak);
            if(!SendJava(0x0c,steer))return false;
            ++authTick;++movePacketsSent;return true;
        }
        auto action=[&](uint32_t kind){java::Writer p;p.Var(static_cast<uint32_t>(runtimeId));p.Var(kind);p.Var(0);return SendJava(0x0b,p);};
        const bool sprint=has(20)||has(25),sneak=has(8)||has(27);
        if(sprint!=javaSentSprint){if(!action(sprint?3:4))return false;javaSentSprint=sprint;}
        if(sneak!=javaSentSneak){if(!action(sneak?0:1))return false;javaSentSneak=sneak;}
        if(javaCameraEntity.load())return true; // isCurrentViewEntity() is false while spectating another entity.
        java::Writer p;auto encoder=javaMovement;const uint32_t id=encoder.Encode(next,input.onGround,p);
        if(!SendJava(id,p))return false;
        javaMovement=encoder;
        ++authTick;++movePacketsSent;
        if(input.hasBlockAction)SendJavaDig(input.blockAction.action,input.blockAction.x,input.blockAction.y,input.blockAction.z,input.blockAction.face);
        return true;
    }
    // Bedrock-style break actions used by shared code paths: start, abort and finish.
    bool GameSession::SendJavaDig(uint32_t action,int x,int y,int z,int face){
        if(action==18||action==26||action==27)return true;
        if(action>2)return false;
        return SendJavaDigging(static_cast<int>(action),x,y,z,face);
    }
    bool GameSession::SendJavaDigging(int action,int x,int y,int z,int face){
        if(action<0||action>5||face<0||face>5)return false;
        java::Writer p;p.U8(static_cast<uint8_t>(action));p.Position(x,y,z);p.U8(static_cast<uint8_t>(face));return SendJava(0x07,p);
    }
    // PlayerControllerMP.syncCurrentPlayItem: C09 only when the selected hotbar slot differs
    // from the slot last reported, including after the server moved the selection with S09.
    void GameSession::JavaSyncHeldItem(){
        int selected;{std::lock_guard lock(statusMutex);selected=std::clamp(inventory.selected,0,8);}
        if(selected==javaSentHeldSlot)return;
        java::Writer p;p.U16(static_cast<uint16_t>(selected));
        if(SendJava(0x09,p))javaSentHeldSlot=selected;
    }
    // Minecraft.runTick: PlayerControllerMP.updateController runs first in every tick.
    void GameSession::JavaTickStart(){
        if(!javaMode||!javaConnection||javaConnection->GetState()!=java::Connection::State::Play)return;
        JavaSyncHeldItem();
        if(javaJoined&&std::clamp(chunkRadius,2,16)!=javaSentViewDistance)JavaSendClientSettings();
    }
    // GameSettings.sendSettingsToServer: sent on join and when the options change.
    void GameSession::JavaSendClientSettings(){
        const int distance=std::clamp(chunkRadius,2,16);
        java::Writer settings;settings.String("en_US");settings.U8(static_cast<uint8_t>(distance));settings.U8(0);settings.U8(1);settings.U8(0x7f);
        if(SendJava(0x15,settings))javaSentViewDistance=distance;
    }
    bool GameSession::SendJavaAttack(uint64_t target){
        JavaSyncHeldItem();
        java::Writer j;j.Var(static_cast<uint32_t>(target));j.Var(1);return SendJava(0x02,j);
    }
    bool GameSession::SendJavaInteractAt(uint64_t target,float x,float y,float z){
        JavaSyncHeldItem();
        java::Writer j;j.Var(static_cast<uint32_t>(target));j.Var(2);j.F32(x);j.F32(y);j.F32(z);return SendJava(0x02,j);
    }
    bool GameSession::SendJavaInteract(uint64_t target){
        JavaSyncHeldItem();
        java::Writer j;j.Var(static_cast<uint32_t>(target));j.Var(0);return SendJava(0x02,j);
    }
    // C08: hit offsets are written as (int)(offset * 16.0F) truncated to a byte.
    bool GameSession::SendJavaBlockPlacement(int x,int y,int z,int face,float hitX,float hitY,float hitZ){
        JavaSyncHeldItem();
        java::Writer p;p.Position(x,y,z);p.U8(static_cast<uint8_t>(face));
        {std::lock_guard lock(statusMutex);java::WriteSlot(p,javaInventory.player[36+std::clamp(inventory.selected,0,8)]);}
        for(float h:{hitX,hitY,hitZ})p.U8(static_cast<uint8_t>(std::isfinite(h)?static_cast<int>(h*16.0f):0));
        return SendJava(0x08,p);
    }
    // PlayerControllerMP.sendUseItem: C08 with position (-1,-1,-1) and direction 255.
    bool GameSession::SendJavaUseItem(){
        JavaSyncHeldItem();
        java::Writer p;p.Position(-1,-1,-1);p.U8(255);
        {std::lock_guard lock(statusMutex);java::WriteSlot(p,javaInventory.player[36+std::clamp(inventory.selected,0,8)]);}
        p.U8(0);p.U8(0);p.U8(0);
        return SendJava(0x08,p);
    }
    // PlayerControllerMP.onStoppedUsingItem: RELEASE_USE_ITEM at BlockPos.ORIGIN facing DOWN.
    bool GameSession::SendJavaReleaseItem(){
        JavaSyncHeldItem();
        return SendJavaDigging(5,0,0,0,0);
    }
    bool GameSession::SendJavaHorseJump(int power){
        java::Writer p;p.Var(static_cast<uint32_t>(runtimeId));p.Var(5);p.Var(static_cast<uint32_t>(power));return SendJava(0x0b,p);
    }
    bool GameSession::SendJavaCreativeSlot(int slot,const java::Slot& item){
        java::Writer p;p.U16(static_cast<uint16_t>(slot));java::WriteSlot(p,item);return SendJava(0x10,p);
    }
    void GameSession::JavaAdjustHeld(int delta){
        std::lock_guard lock(statusMutex);auto& slot=javaInventory.player[36+std::clamp(inventory.selected,0,8)];
        if(java::Empty(slot))return;java::Count(slot,slot.count+delta);SyncJavaInventoryLocked();
    }
    java::Slot GameSession::JavaHeldStack() const {
        std::lock_guard lock(statusMutex);return javaInventory.player[36+std::clamp(inventory.selected,0,8)];
    }
    java::Slot GameSession::JavaInventoryStack(int playerSlot) const {
        std::lock_guard lock(statusMutex);return playerSlot>=0&&playerSlot<45?javaInventory.player[playerSlot]:java::Slot{};
    }
    namespace {
        // Block.getItem and Block.getDamageValue for Minecraft.middleClickMouse.
        std::optional<std::pair<int,int>> PickedItem(uint16_t state){
            const int id=state>>4,meta=state&15;
            switch(id){
            case 0:case 8:case 9:case 10:case 11:case 36:case 51:case 90:case 119:return std::nullopt;
            case 26:return std::pair{355,0};case 64:return std::pair{324,0};case 71:return std::pair{330,0};
            case 193:case 194:case 195:case 196:case 197:return std::pair{427+id-193,0};
            case 55:return std::pair{331,0};case 93:case 94:return std::pair{356,0};case 149:case 150:return std::pair{404,0};
            case 63:case 68:return std::pair{323,0};case 117:return std::pair{379,0};case 118:return std::pair{380,0};
            case 140:return std::pair{390,0};case 144:return std::pair{397,0};case 83:return std::pair{338,0};
            case 92:return std::pair{354,0};case 132:return std::pair{287,0};case 59:return std::pair{295,0};
            case 141:return std::pair{391,0};case 142:return std::pair{392,0};case 115:return std::pair{372,0};
            case 104:return std::pair{361,0};case 105:return std::pair{362,0};case 127:return std::pair{351,3};
            case 62:return std::pair{61,0};case 124:return std::pair{123,0};case 74:return std::pair{73,0};case 75:return std::pair{76,0};
            case 43:return std::pair{44,meta&7};case 125:return std::pair{126,meta&7};case 181:return std::pair{182,meta&7};
            case 44:case 126:case 182:return std::pair{id,meta&7};
            case 34:return std::pair{(meta&8)?29:33,0};case 176:case 177:return std::pair{425,0};
            case 178:return std::pair{151,0};case 60:return std::pair{3,0};
            case 1:case 5:case 12:case 19:case 24:case 179:case 35:case 159:case 95:case 160:case 171:case 38:case 97:case 98:case 139:case 168:case 31:
                return std::pair{id,meta};
            case 3:return std::pair{3,meta==2?0:meta};
            case 6:return std::pair{6,meta&7};
            case 17:case 162:case 18:case 161:return std::pair{id,meta&3};
            case 145:return std::pair{145,meta>>2};
            case 155:return std::pair{155,meta>=2?2:meta};
            case 175:return std::pair{175,meta&7};
            default:return std::pair{id,0};
            }
        }
        bool HasSubtypes(int item){
            switch(item){
            case 1:case 3:case 5:case 6:case 12:case 17:case 162:case 18:case 161:case 19:case 24:case 179:case 35:case 159:case 95:case 160:
            case 171:case 38:case 44:case 126:case 182:case 97:case 98:case 139:case 145:case 155:case 168:case 31:case 175:
            case 263:case 322:case 349:case 350:case 351:case 373:case 383:case 397:case 425:return true;
            default:return false;
            }
        }
    }
    // Minecraft.middleClickMouse with InventoryPlayer.setCurrentItem. Creative players get the
    // stack in the selected hotbar slot and send it with C10.
    bool GameSession::JavaPickBlock(int x,int y,int z){
        const auto raw=netLevel.GetJavaBlock(x,y,z);if(!raw)return false;
        const auto picked=PickedItem(*raw);if(!picked)return false;
        return JavaPickItem(picked->first,picked->second);
    }
    bool GameSession::JavaPickEntity(uint64_t target){
        if(GameType()!=1)return false;
        entity::Entity e;if(!entities.Find(target,e))return false;
        static constexpr std::pair<std::string_view,int> objects[]={{"minecraft:painting",321},{"minecraft:leash_knot",420},{"minecraft:item_frame",389},
            {"minecraft:boat",333},{"minecraft:minecart",328}};
        for(const auto& [type,item]:objects)if(e.type==type)return JavaPickItem(item==328&&e.variant>0&&e.variant<=6?std::array{328,342,343,407,328,408,422}[e.variant]:item,0);
        static constexpr std::pair<std::string_view,int> mobs[]={{"minecraft:creeper",50},{"minecraft:skeleton",51},{"minecraft:spider",52},{"minecraft:giant",53},
            {"minecraft:zombie",54},{"minecraft:slime",55},{"minecraft:ghast",56},{"minecraft:zombie_pigman",57},{"minecraft:enderman",58},{"minecraft:cave_spider",59},
            {"minecraft:silverfish",60},{"minecraft:blaze",61},{"minecraft:magma_cube",62},{"minecraft:bat",65},{"minecraft:witch",66},{"minecraft:endermite",67},
            {"minecraft:guardian",68},{"minecraft:pig",90},{"minecraft:sheep",91},{"minecraft:cow",92},{"minecraft:chicken",93},{"minecraft:squid",94},
            {"minecraft:wolf",95},{"minecraft:mooshroom",96},{"minecraft:ocelot",98},{"minecraft:horse",100},{"minecraft:rabbit",101},{"minecraft:villager",120}};
        for(const auto& [type,id]:mobs)if(e.type==type)return JavaPickItem(383,id);
        return false;
    }
    bool GameSession::JavaPickItem(int item,int damage){
        const bool creative=GameType()==1;const bool subtypes=HasSubtypes(item);
        std::optional<java::Slot> send;int sendSlot=0;
        {
            std::lock_guard lock(statusMutex);
            auto matches=[&](const java::Slot& s){return !java::Empty(s)&&s.id==item&&(!subtypes||s.damage==damage);};
            int found=-1;
            for(int i=0;i<36&&found<0;++i)if(matches(javaInventory.player[i<9?36+i:i]))found=i;
            if(found>=0&&found<9)inventory.selected=found;
            else if(creative){
                for(int i=0;i<9;++i)if(java::Empty(javaInventory.player[36+i])){inventory.selected=i;break;}
                const int count=found>=0?javaInventory.player[found].count:1;
                javaInventory.player[36+inventory.selected]=java::MakeStack(item,count,damage);
                send=javaInventory.player[36+inventory.selected];sendSlot=36+inventory.selected;SyncJavaInventoryLocked();
            }else return false;
        }
        if(send)return SendJavaCreativeSlot(sendSlot,*send);
        return true;
    }
    // PlayerControllerMP.isRidingHorse.
    bool GameSession::JavaRidingHorse() const {
        const int64_t vehicle=ridingUid.load();if(!vehicle)return false;
        entity::Entity e;return entities.FindUnique(vehicle,e)&&e.type=="minecraft:horse";
    }
    // PlayerCapabilities follow the game type (WorldSettings.GameType.configurePlayerCapabilities).
    void GameSession::JavaApplyGameType(int type){
        gameType=type;ApplyGameTypeAbilities(type);
        if(type==1){javaInvulnerable=true;}
        else if(type==6){mayFly=true;isFlying=true;noClip=true;instabuild=false;javaInvulnerable=true;}
        else {javaInvulnerable=false;}
        ++abilitiesSeq;
    }
    GameSession::ItemStackInfo GameSession::JavaItemView(const java::Slot& item){
        ItemStackInfo view;
        if(java::Empty(item))return view;
        view.name=java::ItemName(item.id,item.damage);view.count=item.count;view.aux=item.damage;view.damage=item.damage;view.networkId=item.id;
        if(item.id==355)view.aux=14; // Java 1.8 beds are red; preserve wire slot metadata separately.
        if(item.id>0&&item.id<=197)view.blockRuntimeId=static_cast<uint32_t>(blockPalette.RuntimeId(JavaBlock(static_cast<uint16_t>((item.id<<4)|(item.damage&15)))));
        auto details=java::DescribeSlot(item);
        view.customName=java::LegacyDisplayText(details.name);view.lore=std::move(details.lore);for(auto& line:view.lore)line=java::LegacyDisplayText(line);view.enchants=std::move(details.enchants);view.canDestroy=std::move(details.canDestroy);
        view.enchanted=!view.enchants.empty();view.hasColor=details.color>=0;view.color=details.color;
        return view;
    }
    void GameSession::SyncJavaInventoryLocked(){
        size_t index=0;
        const java::Slot empty;
        auto sync=[&](ItemStackInfo& dst,const java::Slot& slot){
            auto& cached=javaSlotViewCache[index++];
            if(!cached||*cached!=slot){dst=JavaItemView(slot);cached=slot;}
        };
        for(int i=0;i<9;i++)sync(inventory.hotbar[i],javaInventory.player[36+i]);
        for(int i=0;i<27;i++)sync(inventory.main[i],javaInventory.player[9+i]);
        for(int i=0;i<4;i++){sync(inventory.armor[i],javaInventory.player[5+i]);sync(inventory.craft[i],javaInventory.player[1+i]);}
        inventory.offhand={};sync(inventory.cursor,javaInventory.cursor);
        sync(inventory.output,workbenchOpen&&!javaInventory.container.empty()?javaInventory.container[0]:javaInventory.player[0]);
        for(int i=0;i<9;i++)sync(inventory.work[i],workbenchOpen&&i+1<static_cast<int>(javaInventory.container.size())?javaInventory.container[i+1]:empty);
        for(int i=0;i<54;i++)sync(inventory.chest[i],!workbenchOpen&&i<static_cast<int>(javaInventory.container.size())?javaInventory.container[i]:empty);
    }
    int GameSession::JavaWireSlotLocked(int addr) const {
        if(addr>=0&&addr<9)return javaInventory.PlayerWire(36+addr);
        if(addr>=9&&addr<36)return javaInventory.PlayerWire(addr);
        if(addr>=kInvArmor0&&addr<kInvArmor0+4)return javaInventory.PlayerWire(5+addr-kInvArmor0);
        if(addr>=kInvCraft0&&addr<kInvOutput)return javaInventory.PlayerWire(1+addr-kInvCraft0);
        if(addr==kInvOutput)return workbenchOpen?0:javaInventory.PlayerWire(0);
        if(addr>=kInvWork0&&addr<kInvSlots&&workbenchOpen)return 1+addr-kInvWork0;
        if(addr>=kInvChest0&&addr<kInvTotal&&!workbenchOpen&&javaInventory.window&&addr-kInvChest0<static_cast<int>(javaInventory.container.size()))return addr-kInvChest0;
        return -1;
    }
    bool GameSession::JavaClickLocked(int slot,int button,int mode){
        if(!inventoryOpen||javaCloseWanted||javaAwaitWindowSync||javaAwaitCursorSync||javaClicks.size()>=128||(slot!=-999&&!javaInventory.At(slot)))return false;
        javaClicks.push_back({slot,button,mode});return true;
    }
    bool GameSession::JavaClick(int addr,int button,int mode){
        bool queued;
        {std::lock_guard lock(statusMutex);queued=JavaClickLocked(addr==-999?-999:JavaWireSlotLocked(addr),button,mode);}
        if(queued)JavaInventoryPump();return queued;
    }
    void GameSession::ResetJavaWindowLocked(){
        javaInventory.Close();javaClicks.clear();javaPendingClicks.clear();javaAwaitWindowSync=javaAwaitCursorSync=false;javaCloseWanted=false;
        inventoryOpen=false;workbenchOpen=workbenchJustOpened=chestJustOpened=false;
        inventory.chestOpen=inventory.horseOpen=false;inventory.chestSlots=0;inventory.furnaceKind=-1;chestWindow=-1;
        inventoryWindow=0;inventoryWindowType=proto::WindowType::Inventory;
        for(int i=0;i<5;i++)javaInventory.player[i]={};
        SyncJavaInventoryLocked();
    }
    // Minecraft.runTick inventory key: C16 OPEN_INVENTORY_ACHIEVEMENT, then GuiInventory.
    // While riding a horse the key sends C0B OPEN_INVENTORY instead (OpenMountInventory).
    bool GameSession::OpenJavaInventory(){
        {std::lock_guard lock(statusMutex);if(javaInventory.window||inventoryOpen)return true;}
        if(!JavaRidingHorse()){java::Writer p;p.Var(2);SendJava(0x16,p);}
        std::lock_guard lock(statusMutex);inventoryOpen=true;javaServerClosed=false;return true;
    }
    bool GameSession::CloseJavaInventory(){
        {std::lock_guard lock(statusMutex);if(javaServerClosed){javaServerClosed=false;return true;}if(!inventoryOpen)return true;javaCloseWanted=true;}
        JavaInventoryPump();return true;
    }
    void GameSession::JavaInventoryPump(){
        std::lock_guard lock(statusMutex);
        const bool waiting=javaAwaitWindowSync||javaAwaitCursorSync;
        const auto now=std::chrono::steady_clock::now();
        if((waiting||!javaPendingClicks.empty())&&now-javaClickAt>=std::chrono::seconds(5)){
            Log("java", "inventory confirmation timed out in window {}",javaInventory.window);
            javaClicks.clear();javaCloseWanted=true;
        }
        // Vanilla sends close immediately and does not wait for a transaction round trip.
        if(javaCloseWanted){java::Writer p;p.U8(javaInventory.window);SendJava(0x0d,p);ResetJavaWindowLocked();return;}
        if(waiting)return;
        bool changed=false;
        while(!javaClicks.empty()&&javaPendingClicks.size()<32){
            const auto click=javaClicks.front();javaClicks.pop_front();
            auto clicked=javaInventory.Click(click.slot,click.button,click.mode,instabuild);
            const uint16_t action=static_cast<uint16_t>(javaInventory.action+1);
            auto p=javaInventory.ClickPacket(click.slot,click.button,click.mode,clicked,action);
            if(!SendJava(0x0e,p)){javaClicks.clear();javaCloseWanted=true;break;}
            javaInventory.action=action;
            if(javaPendingClicks.empty())javaClickAt=now;
            javaPendingClicks.push_back(action);changed=true;
        }
        if(changed){if(javaInventory.window)JavaWindowChangedLocked();SyncJavaInventoryLocked();}
    }
    bool GameSession::JavaWindowPacket(uint32_t id,java::Reader& in){
        if(id==0x2d){ // S2D: every type opens a screen and takes the server's window id.
            auto window=in.U8();auto type=in.String(32*4);auto title=Chat(in.String());int count=in.U8();
            int horse=-1;if(type=="EntityHorse")horse=static_cast<int32_t>(in.U32());
            if(!in.ok)return false;
            auto spec=java::DescribeWindow(type,count);
            if(spec&&horse>=0){entity::Entity e;if(!entities.Find(static_cast<uint64_t>(horse),e)||e.type!="minecraft:horse")spec.reset();}
            if(!spec)return true;
            std::lock_guard lock(statusMutex);ResetJavaWindowLocked();javaInventory.Open(window,*spec);JavaWindowOpenedLocked();inventoryOpen=true;javaServerClosed=false;inventoryWindow=window;
            workbenchOpen=spec->kind==java::WindowKind::Workbench;workbenchJustOpened=workbenchOpen;
            inventory.chestOpen=!workbenchOpen;inventory.chestFitRows=true;inventory.chestSlots=workbenchOpen?0:spec->slots;inventory.chestTitle=std::move(title);
            inventory.furnaceKind=spec->kind==java::WindowKind::Furnace?0:-1;
            chestWindow=workbenchOpen?-1:window;chestJustOpened=!workbenchOpen;
            inventoryWindowType=workbenchOpen?proto::WindowType::Workbench:inventory.furnaceKind>=0?proto::WindowType::Furnace:proto::WindowType::Container;
            SyncJavaInventoryLocked();return true;
        }
        // S2E: EntityPlayerSP.closeScreenAndDropStack ignores the window id and closes any screen.
        if(id==0x2e){in.U8();if(!in.ok)return false;std::lock_guard lock(statusMutex);const bool open=inventoryOpen||javaInventory.window;ResetJavaWindowLocked();if(open)javaServerClosed=true;return true;}
        if(id==0x2f){ // S2F: the window id is a signed byte.
            const int window=static_cast<int8_t>(in.U8());const int slot=static_cast<int16_t>(in.U16());java::Slot item;if(!java::ReadSlot(in,item))return false;
            std::lock_guard lock(statusMutex);bool changed=false;
            if(window==-1){javaInventory.cursor=std::move(item);javaAwaitCursorSync=false;changed=true;}
            else if(window==0&&slot>=36&&slot<45){javaInventory.player[slot]=std::move(item);changed=true;}
            else if(window==javaInventory.window){
                if(auto* target=javaInventory.window?javaInventory.At(slot):(slot>=0&&slot<45?&javaInventory.player[slot]:nullptr)){*target=std::move(item);changed=true;}
                if(changed&&javaInventory.window)JavaWindowChangedLocked();
            }
            if(changed)SyncJavaInventoryLocked();return true;
        }
        if(id==0x30){ // S30: putStacksInSlots for the player container or the open window.
            uint8_t window=in.U8();uint16_t count=in.U16();if(count>in.Remaining()/2)return false;
            std::vector<java::Slot> slots(count);for(auto& item:slots)if(!java::ReadSlot(in,item))return false;
            std::lock_guard lock(statusMutex);
            if(window==0){const size_t n=std::min<size_t>(slots.size(),45);for(size_t i=0;i<n;++i)javaInventory.player[i]=std::move(slots[i]);if(javaInventory.window==0)javaAwaitWindowSync=false;SyncJavaInventoryLocked();}
            else if(window==javaInventory.window){javaInventory.PutStacks(slots);JavaWindowChangedLocked(true);javaAwaitWindowSync=false;SyncJavaInventoryLocked();}
            return true;
        }
        if(id==0x31){auto window=in.U8();auto key=static_cast<int16_t>(in.U16());auto value=static_cast<int16_t>(in.U16());if(!in.ok)return false;
            std::lock_guard lock(statusMutex);if(window==javaInventory.window&&key>=0&&key<static_cast<int>(std::size(javaInventory.property)))javaInventory.property[key]=value;return true;}
        if(id==0x32){ // S32: reply to a rejected action of the player container (0) or the open window.
            auto window=in.U8();auto action=in.U16();bool accepted=in.U8()!=0;if(!in.ok)return false;
            std::lock_guard lock(statusMutex);
            if(window!=0&&window!=javaInventory.window)return true;
            const bool ours=window==javaInventory.window&&std::ranges::find(javaPendingClicks,action)!=javaPendingClicks.end();
            if(!accepted){
                java::Writer ack;ack.U8(window);ack.U16(action);ack.U8(1);if(!SendJava(0x0f,ack))return false;
                // A rejected click of ours is followed by S30 and the cursor S2F; the server
                // ignores further clicks until this reply. Other ids (for example latency
                // probes) only need the reply.
                if(ours){javaClicks.clear();javaPendingClicks.clear();javaAwaitWindowSync=javaAwaitCursorSync=true;javaClickAt=std::chrono::steady_clock::now();}
            }else if(ours&&std::erase(javaPendingClicks,action))javaClickAt=std::chrono::steady_clock::now();
            return true;
        }
        return true;
    }
    bool GameSession::SendJavaPlace(int x,int y,int z,int face,const float click[3]){
        if(face<0||(face>5&&face!=255))return false;
        if(face==255)return SendJavaUseItem();
        return SendJavaBlockPlacement(x,y,z,face,click[0],click[1],click[2]);
    }
    std::optional<std::string> GameSession::JavaNameTag(const entity::Entity& e,bool pointed,bool near,bool ridden) const {
        if(e.spectator||e.isItem||e.dying||e.scale<=0)return std::nullopt;
        if(!e.isPlayer){
            // Render.canRenderName (not living): only always-shown custom names.
            // RenderArmorStand.canRenderName: getAlwaysRenderNameTag, invisible or not.
            // RenderLiving.canRenderName: visible, not ridden, and always shown or pointed at.
            if(e.nameTag.empty())return std::nullopt;
            const bool always=e.alwaysShowNameTag.value_or(false);
            static constexpr std::string_view kNotLiving[]={"minecraft:minecart","minecraft:boat","minecraft:item_frame","minecraft:painting",
                "minecraft:falling_block","minecraft:tnt","minecraft:xp_orb","minecraft:arrow","minecraft:ender_crystal","minecraft:leash_knot",
                "minecraft:snowball","minecraft:egg","minecraft:fireball","minecraft:small_fireball","minecraft:ender_pearl","minecraft:wither_skull",
                "minecraft:potion","minecraft:splash_potion","minecraft:xp_bottle","minecraft:fireworks_rocket","minecraft:eye_of_ender_signal","minecraft:fishing_hook"};
            const bool living=std::ranges::find(kNotLiving,e.type)==std::end(kNotLiving);
            if(e.type=="minecraft:armor_stand"||!living)return always?std::optional<std::string>(java::LegacyDisplayText(e.nameTag)):std::nullopt;
            if(e.HiddenByMetadata()||ridden||!(always||pointed))return std::nullopt;
            return java::LegacyDisplayText(e.nameTag);
        }
        if(e.name.empty())return std::nullopt;
        std::lock_guard lock(serverUiMutex);
        // RendererLivingEntity.canRenderName for another player: a team decides alone;
        // without a team the player must be visible and carry no passenger.
        const auto* team=javaTeams.Find(e.name);
        if(team){if(!javaTeams.NameVisible(e.name,playerName,false))return std::nullopt;}
        else if(ridden||(e.HiddenByMetadata()&&GameType()!=6))return std::nullopt;
        std::string label=javaTeams.Format(e.name);
        if(near&&!javaDisplayObjectives[2].empty()){
            auto id=javaScoreIds.find(e.name);auto obj=objectives.find(javaDisplayObjectives[2]);
            if(id!=javaScoreIds.end()&&obj!=objectives.end()){
                auto score=scoreValues.find({obj->first,id->second});
                if(score!=scoreValues.end())label+="\n§r"+std::to_string(score->second.score)+" "+obj->second.display;
            }
        }
        return java::LegacyDisplayText(label);
    }
    void GameSession::ApplyJavaMetadata(uint64_t eid,const std::vector<java::Metadata>& metadata){
        entity::Entity e;const bool known=entities.Find(eid,e);uint64_t flags=known?e.flags:0;bool changed=false;
        for(const auto& m:metadata){
            if(m.index==0&&m.type==0){flags=(flags&~63ull)|(static_cast<uint8_t>(m.integer)&63);changed=true;
                if(eid==runtimeId)javaSprintState=(m.integer&8)?1:0;} // EntityPlayerSP.isSprinting reads this flag.
            if(m.index==1&&m.type==1&&eid==runtimeId){std::lock_guard lock(statusMutex);vitals.air=std::max(0,m.integer);}
            if(m.index==2&&m.type==4&&(!e.isPlayer||!m.text.empty()))entities.SetNameTag(eid,m.text);
            if(m.index==3&&m.type==0)entities.SetAlwaysShowNameTag(eid,m.integer!=0);
            if((m.index==23||m.index==24)&&m.type==4&&e.type=="minecraft:minecart"){std::lock_guard lock(worldExtraMutex);auto& c=javaCommandMinecarts[eid];(m.index==23?c.first:c.second)=m.text;}
            // Protocol 47 armor stands have independent small and marker bits.
            // Marker stands are point-sized, including for label placement and targeting.
            if(m.index==10&&m.type==0&&e.type=="minecraft:armor_stand") {
                const bool marker=(m.integer&0x10)!=0,small=(m.integer&1)!=0;
                entities.SetBoundingBox(eid,marker?0.f:small?.25f:.5f,marker?0.f:small?.9875f:1.975f);
            }
            if(m.index==10&&m.type==0&&e.isPlayer)entities.SetJavaSkinParts(eid,static_cast<uint8_t>(m.integer));
            if(m.index==6&&m.type==3&&std::isfinite(m.real)){if(eid==runtimeId){std::lock_guard lock(statusMutex);vitals.health=std::max(0.f,m.real);}else entities.SetHealth(eid,m.real);}
            if(m.index==12&&m.type==0&&(e.type=="minecraft:zombie"||e.type=="minecraft:zombie_pigman"||e.type=="minecraft:pig"||e.type=="minecraft:sheep"||e.type=="minecraft:cow"||e.type=="minecraft:chicken"||e.type=="minecraft:villager"||e.type=="minecraft:horse"||e.type=="minecraft:rabbit"||e.type=="minecraft:mooshroom"||e.type=="minecraft:ocelot"||e.type=="minecraft:wolf")){
                const bool baby=(e.type=="minecraft:zombie"||e.type=="minecraft:zombie_pigman")?m.integer!=0:m.integer<0;
                flags=(flags&~entity::flag::Baby)|(baby?entity::flag::Baby:0);changed=true;
            }
            if(m.index==16&&m.type==0&&e.type=="minecraft:sheep"){
                entities.SetVariant(eid,std::nullopt,std::nullopt,m.integer&15);flags=(flags&~entity::flag::Sheared)|((m.integer&16)?entity::flag::Sheared:0);changed=true;
            }
            if(m.index==16&&m.type==0&&(e.type=="minecraft:slime"||e.type=="minecraft:magma_cube"))entities.SetScale(eid,static_cast<float>(std::clamp(m.integer,1,127)));
            if(m.index==10&&m.type==5&&e.type=="minecraft:item"&&m.item.id>=0){
                const auto name=java::ItemName(m.item.id,m.item.damage);uint32_t block=0;
                if(m.item.id<=197)block=static_cast<uint32_t>(blockPalette.RuntimeId(JavaBlock(static_cast<uint16_t>((m.item.id<<4)|(m.item.damage&15)))));
                entities.AddItem(eid,eid,e.pos,name,m.item.count,m.item.damage,block,false);
            }
            if(m.type==5&&e.type=="minecraft:item_frame"&&m.index==8){
                entities.SetHeld(eid,java::ItemName(m.item.id,m.item.damage),m.item.damage);
            }
            if(m.type==0&&e.type=="minecraft:item_frame"&&m.index==9){
                entities.SetProperty(eid,"item_frame_rotation",static_cast<float>(m.integer&7));
            }
        }
        if(changed){if(eid==runtimeId){std::lock_guard lock(attrMutex);ownFlagWords[0]=(ownFlagWords[0]&~63ull)|(flags&63);ownFlagWordsKnown[0]=true;}else entities.SetFlags(eid,flags);}
    }
    bool GameSession::HandleJavaPacket(uint32_t id,java::Reader& in){
        // A known packet must consume its complete body, as the reference client does.
        return DecodeJavaPacket(id,in)&&in.ok&&in.Remaining()==0;
    }
    bool GameSession::DecodeJavaPacket(uint32_t id,java::Reader& in){
        switch(id){
        case 0x00:{java::Writer p;p.Var(in.Var());return in.ok&&SendJava(0,p);}
        case 0x01:{ // Join Game
            const auto eid=in.U32();auto mode=in.U8();int dim=static_cast<int8_t>(in.U8());int difficulty=in.U8();in.U8();auto type=in.String(64);in.U8();if(!in.ok)return false;
            // GameType.getByID(mode & ~8): unknown ids are Survival.
            const int baseMode=mode&~8;const int joinType=baseMode==3?6:(baseMode>=0&&baseMode<=2?baseMode:0);
            runtimeId=eid;uniqueId=eid;hardcore=(mode&8)!=0;isFlying=false;JavaApplyGameType(joinType);javaSkyLight=dim==0;javaWireDimension=dim;dimensionId=Dimension(dim);flatWorld=type=="flat";ridingUid=0;javaCameraEntity=0;
            {std::lock_guard lock(worldMutex);world.known=true;world.difficulty=difficulty;world.worldGameMode=gameType;}
            playerName=javaConnection->Username();playerUuid=java::CanonicalUuid(javaConnection->UUID());entities.SetSelf(runtimeId,playerUuid);
            {std::lock_guard lock(tabMutex);auto textures=javaOwnTextures.value_or(java::Textures{});if(!javaOwnTextures)textures.slim=java::DefaultSlim(playerUuid);QueueJavaSkin(playerUuid,textures);}worldSerial=NextJavaWorld();javaJoined=true;
            JavaSendClientSettings();
            java::Writer brand;brand.String("MC|Brand");brand.String("vanilla");SendJava(0x17,brand);
            return true;
        }
        case 0x02:{auto text=java::ReadRichChat(in.String());uint8_t where=in.U8();if(in.ok){if(where==2){std::lock_guard lock(statusMutex);titleText.SetAction(text.text,TitleText::Clock::now());}else PushJavaChat(std::move(text));}return in.ok;}
        case 0x03:{serverTick=in.U64();auto ticks=static_cast<int64_t>(in.U64());if(in.ok){NoteTime(ticks==INT64_MIN?0:std::abs(ticks));SetDayCycle(ticks>=0);}return in.ok;}
        case 0x05:{int x,y,z;in.Position(x,y,z);if(in.ok){worldSpawn[0]=x;worldSpawn[1]=y;worldSpawn[2]=z;haveWorldSpawn=true;}return in.ok;}
        case 0x06:{float health=in.F32();auto hunger=static_cast<int32_t>(in.Var());float saturation=in.F32();if(!in.ok)return false;
            if(!std::isfinite(health))health=0;if(!std::isfinite(saturation))saturation=0;
            {std::lock_guard lock(statusMutex);vitals.health=health;vitals.hunger=float(hunger);vitals.saturation=saturation;vitals.known=true;}if(health<=0){std::lock_guard lock(deathMutex);deathCause="";deathPending=true;}return true;}
        case 0x07:{ // Respawn, including proxy dimension switches on the same connection.
            const int dim=static_cast<int32_t>(in.U32());const auto difficulty=in.U8();const auto mode=in.U8();
            const auto type=in.String(16*4);if(!in.ok||in.Remaining())return false;
            const bool dimensionChanged=javaWireDimension!=dim;
            Log("java", "respawn dimension {} -> {} (reload={})", javaWireDimension, dim, dimensionChanged);
            initializedSent=false;gotSpawn=false;haveStartPos=false;
            {std::lock_guard lock(crackMutex);crackStates.clear();}
            DropFormsForWorldChange();ResetJavaPlayExtras(false);
            // Compare the wire IDs, not the three render dimensions: proxy IDs can map to the same render dimension.
            // A normal same-dimension death keeps the existing WorldClient, just as vanilla does.
            if(dimensionChanged){
                netLevel.Clear();blockEntities.Clear();entities.Clear();entities.SetSelf(runtimeId,playerUuid);
                haveWorldSpawn=false;
                for(const auto& [uuid,texture]:javaSkinRequests){if(auto cached=javaSkinCache.find(SkinCacheKey(texture));cached!=javaSkinCache.end())entities.SetSkin(uuid,cached->second);}
            }
            serverMotions.clear();
            // Minecraft.setDimensionAndSpawnPlayer creates a new EntityPlayerSP: empty inventory,
            // hotbar slot 0, a new player container, default attributes and no vehicle. The
            // controller (and the hotbar slot it last reported) is kept.
            {std::lock_guard lock(statusMutex);const bool wasOpen=inventoryOpen||javaInventory.window;ResetJavaWindowLocked();javaInventory.ResetPlayer();javaCreativeSnapshot={};inventory.selected=0;javaSlotViewCache={};SyncJavaInventoryLocked();javaServerClosed=wasOpen;activeEffects.clear();vitals.maxHealth=20;}
            {std::lock_guard lock(attrMutex);ownAttributes["minecraft:movement"]=0.1f;javaMovementAttribute={};}javaSprintState=-1;
            ridingUid=0;javaCameraEntity=0;SetJavaSleeping(runtimeId,false);
            pose={};javaMovement={};javaPosition={};javaSentSprint=javaSentSneak=false;javaSkyLight=dim==0;javaWireDimension=dim;dimensionId=Dimension(dim);flatWorld=type=="flat";
            isFlying=false;JavaApplyGameType(mode==3?6:(mode<=2?static_cast<int>(mode):0));worldSerial=NextJavaWorld();{std::lock_guard lock(worldMutex);world.difficulty=difficulty;world.worldGameMode=gameType;}{std::lock_guard lock(deathMutex);deathPending=false;}return true;}
        case 0x08:{ // NetHandlerPlayClient.handlePlayerPosLook (relative to the current client pose).
            java::PositionLook next,previous{javaPosition,pose.yaw,pose.pitch,0};
            if(!javaJoined||!java::ReadPositionLook(in,previous,next))return false;
            const auto [x,y,z]=next.position;
            // Entity.setPositionAndRotation stores yaw % 360 and pitch % 360 (Java float remainder).
            const float yaw=std::fmod(next.yaw,360.0f),pitch=std::fmod(next.pitch,360.0f);
            const bool initial=!pose.known;javaPosition=next.position;
            pose={float(x),float(y),float(z),yaw,pitch,yaw,pose.onGround,true};
            if(initial){startPos[0]=float(x);startPos[1]=float(y);startPos[2]=float(z);haveStartPos=true;}
            ServerMotion motion;motion.poseChanged=true;motion.teleport=true;motion.hasRotation=true;
            motion.pos[0]=x;motion.pos[1]=y;motion.pos[2]=z;motion.yaw=yaw;motion.pitch=pitch;motion.javaRelativeAxes=next.relative&7;
            QueueServerMotion(motion);
            // The reply is sent immediately and does not update the reported position used by
            // onUpdateWalkingPlayer, so the next tick still compares against the old values.
            java::Writer p;p.F64(x);p.F64(y);p.F64(z);p.F32(yaw);p.F32(pitch);p.U8(0);
            if(!SendJava(0x06,p))return false;
            gotSpawn=true;initializedSent=true;state=State::InGame;
            if(initial)Log("java", "initial position acknowledged in dimension {} ({} columns received)",javaWireDimension,chunksReceived.load());
            return true;
        }
        case 0x09:{const int slot=static_cast<int8_t>(in.U8());if(!in.ok)return false;if(slot>=0&&slot<9){std::lock_guard lock(statusMutex);inventory.selected=slot;}return true;}
        case 0x04:{auto eid=in.Var();int slot=static_cast<int16_t>(in.U16());java::Slot item;if(!java::ReadSlot(in,item))return false;auto name=java::ItemName(item.id,item.damage);if(slot==0)entities.SetHeld(eid,name,item.damage);else if(slot>=1&&slot<=4){auto details=java::DescribeSlot(item);entities.SetArmor(eid,4-slot,name,details.color,!details.enchants.empty());}return true;}
        case 0x0a:{auto eid=in.Var();int x,y,z;in.Position(x,y,z);if(!in.ok||in.Remaining())return false;
            SetJavaSleeping(eid,true);
            const double bx=x+.5,by=y+.6875,bz=z+.5;
            if(eid==runtimeId){ServerMotion m;m.poseChanged=true;m.teleport=true;m.pos[0]=bx;m.pos[1]=by;m.pos[2]=bz;QueueServerMotion(m);javaPosition={bx,by,bz};}
            else{entity::Entity e;if(entities.Find(eid,e))entities.MoveJava(eid,{bx,by,bz},false,true,std::nullopt,std::nullopt,true);}return true;}
        case 0x0b:{auto eid=in.Var();auto action=in.U8();if(!in.ok)return false;if(action==0)entities.Swing(eid);else if(action==1){if(eid==runtimeId)NoteHurt();else entities.Hurt(eid);}else if(action==2)SetJavaSleeping(eid,false);return true;}
        case 0x0c:{auto eid=in.Var();auto uuid=HexUuid(in.Raw(16));auto pos=EntityPosition(in);float yaw=Angle(in.U8()),pitch=Angle(in.U8());auto item=static_cast<int16_t>(in.U16());std::vector<java::Metadata> meta;if(!java::ReadMetadata(in,meta))return false;std::string name;int mode=-1;{std::lock_guard lock(tabMutex);for(auto& p:tabPlayers)if(p.uuid==uuid){name=p.name;p.uid=eid;mode=p.javaGameMode;break;}if(!javaSkinRequests.contains(uuid)){java::Textures textures;textures.slim=java::DefaultSlim(uuid);QueueJavaSkin(uuid,textures);}}entities.AddPlayer(eid,eid,uuid,name,pos,pitch,yaw,yaw,0,java::ItemName(item,0));entities.SetJavaPlayerInfo(uuid,name,mode);entities.SetBoundingBox(eid,.6f,1.8f);ApplyJavaMetadata(eid,meta);return true;}
        case 0x0d:{auto item=in.Var(),collector=in.Var();if(in.ok)entities.Pickup(item,collector);return in.ok;}
        case 0x0e:{auto eid=in.Var();auto kind=in.U8();auto pos=EntityPosition(in);float pitch=Angle(in.U8()),yaw=Angle(in.U8());int32_t data=static_cast<int32_t>(in.U32());glm::dvec3 velocity{0};if(data>0)velocity=EntityVelocity(in);if(!in.ok)return false;auto type=ObjectType(kind);if(!type.empty()){
            int variant=kind==10?data:0;
            if(kind==70){const uint32_t packed=static_cast<uint32_t>(data);const auto raw=static_cast<uint16_t>(((packed&0xfff)<<4)|((packed>>12)&15));variant=blockPalette.RuntimeId(JavaBlock(raw));}
            entities.AddEntity(eid,eid,type,pos,pitch,yaw,yaw,0,1,variant,0,0,true);
            if(kind==1)entities.SetBoundingBox(eid,1.5f,.6f);
            else if(kind==10)entities.SetBoundingBox(eid,.98f,.7f);
            else if(kind==71){entities.SetBoundingBox(eid,.75f,.75f);entities.SetProperty(eid,"item_frame_direction",static_cast<float>(data));}
            else if(kind==78)entities.SetBoundingBox(eid,.5f,1.975f);
            if(data>0&&kind!=71)entities.SetMotion(eid,velocity);
        }return true;}
        case 0x0f:{auto eid=in.Var();auto type=MobType(in.U8());auto pos=EntityPosition(in);float yaw=Angle(in.U8()),pitch=Angle(in.U8()),head=Angle(in.U8());auto velocity=EntityVelocity(in);std::vector<java::Metadata> meta;if(!java::ReadMetadata(in,meta))return false;if(!type.empty()){entities.AddEntity(eid,eid,type,pos,pitch,yaw,head,0,1,0,0,0,true);entities.SetMotion(eid,velocity);ApplyJavaMetadata(eid,meta);}return true;}
        case 0x10:{auto eid=in.Var();auto motive=in.String(128);int x,y,z;in.Position(x,y,z);auto direction=in.U8();if(in.ok){entities.AddEntity(eid,eid,"minecraft:painting",{x+.5,y+.5,z+.5},0,90.f*direction,90.f*direction,0,1,0,0,0);entities.SetPropertyText(eid,"painting_motive",motive);entities.SetProperty(eid,"painting_direction",static_cast<float>(direction));}return in.ok;}
        case 0x11:{auto eid=in.Var();auto pos=EntityPosition(in);auto count=in.U16();if(in.ok)entities.AddEntity(eid,eid,"minecraft:xp_orb",pos,0,0,0,0,1,count,0,0);return in.ok;}
        case 0x12:{auto eid=in.Var();double x=java::WireVelocity(in.U16()),y=java::WireVelocity(in.U16()),z=java::WireVelocity(in.U16());if(!in.ok)return false;if(eid==runtimeId){ServerMotion m;m.hasVelocity=true;m.javaVelocity={x,y,z};QueueServerMotion(m);}else entities.SetMotion(eid,{x,y,z});return true;}
        case 0x13:{auto count=in.Var();if(count>in.Remaining())return false;for(uint32_t i=0;i<count;i++){const auto eid=in.Var();if(!in.ok)return false;if(static_cast<int64_t>(eid)==ridingUid.load())ridingUid=0;entities.RemoveRuntime(eid);}return in.ok;}
        case 0x14:{ // S14 base packet has no coordinates or rotation; do not reset the entity pose.
            in.Var();return in.ok&&in.Remaining()==0;}
        case 0x15:case 0x16:case 0x17:{auto eid=in.Var();double x=0,y=0,z=0;float yaw=0,pitch=0;bool move=id!=0x16,look=id!=0x15;if(move){x=static_cast<int8_t>(in.U8())/32.0;y=static_cast<int8_t>(in.U8())/32.0;z=static_cast<int8_t>(in.U8())/32.0;}if(look){yaw=Angle(in.U8());pitch=Angle(in.U8());}bool ground=in.U8()!=0;if(in.ok)entities.MoveJava(eid,{x,y,z},true,move,look?std::optional<float>(yaw):std::nullopt,look?std::optional<float>(pitch):std::nullopt,ground);return in.ok;}
        case 0x18:{auto eid=in.Var();double x=static_cast<int32_t>(in.U32())/32.0,y=static_cast<int32_t>(in.U32())/32.0,z=static_cast<int32_t>(in.U32())/32.0;float yaw=Angle(in.U8()),pitch=Angle(in.U8());bool ground=in.U8()!=0;if(in.ok)entities.MoveJava(eid,{x,y,z},false,true,yaw,pitch,ground);return in.ok;}
        case 0x19:{auto eid=in.Var();float head=Angle(in.U8());if(in.ok)entities.RotateJavaHead(eid,head);return in.ok;}
        case 0x1a:{
            java::EntityStatus event;
            if (!java::ReadEntityStatus(in, event)) return false;
            const auto eid = event.entity;
            const auto action = event.status;
            if (action == 2 || action == 3) {
                const bool self = eid == runtimeId;
                entity::Entity e;
                const bool known = !self && entities.Find(eid, e);
                // EntityLivingBase.handleStatusUpdate plays the player's sound at
                // the damaged entity, not at the attacker. An attack or arm swing
                // alone does not prove a hit and must never synthesize hurt audio.
                if (self || (known && e.isPlayer)) {
                    static thread_local std::mt19937 rng{std::random_device{}()};
                    std::uniform_real_distribution<float> random(0.f, 1.f);
                    SoundRequest sound;
                    sound.name = java::PlayerStatusSound(action);
                    sound.x = float(self ? javaPosition[0] : e.pos.x);
                    sound.y = float(self ? javaPosition[1] : e.pos.y);
                    sound.z = float(self ? javaPosition[2] : e.pos.z);
                    const float a = random(rng), b = random(rng);
                    sound.pitch = java::LivingDamagePitch(a, b);
                    sound.serverInitiated = true;
                    PushSound(std::move(sound));
                }
                if (action == 2) {
                    if (self) NoteHurt(); else entities.Hurt(eid);
                } else entities.Die(eid);
            } else if (action == 9 && eid == runtimeId) serverStoppedUsingItem = true;
            return true;
        }
        case 0x1b:{auto eid=static_cast<int32_t>(in.U32()),vehicle=static_cast<int32_t>(in.U32());bool leash=in.U8()!=0;if(!in.ok)return false;
            if(leash)return true;
            entity::Entity mount;const bool known=vehicle>=0&&entities.Find(static_cast<uint64_t>(vehicle),mount);
            if(static_cast<uint64_t>(static_cast<uint32_t>(eid))==runtimeId){
                const int64_t old=ridingUid.load();
                if(known){
                    ridingUid=vehicle;
                    if(!old){std::lock_guard lock(statusMutex);titleText.SetAction("Press LSHIFT to dismount",TitleText::Clock::now());}
                }else if(old){
                    // Dismounting places the rider on top of the old vehicle.
                    ridingUid=0;entity::Entity previous;
                    if(entities.FindUnique(old,previous)){
                        ServerMotion m;m.poseChanged=true;m.teleport=true;m.hasRotation=true;m.javaRelativeAxes=7;
                        float height=previous.boxHeight;
                        if(height<=0)height=previous.type=="minecraft:horse"?1.6f:previous.type=="minecraft:pig"?.9f:previous.type=="minecraft:boat"?.6f:previous.type=="minecraft:minecart"?.7f:1.f;
                        m.pos[0]=previous.pos.x;m.pos[1]=previous.pos.y+height;m.pos[2]=previous.pos.z;m.yaw=pose.yaw;m.pitch=pose.pitch;
                        QueueServerMotion(m);javaPosition={m.pos[0],m.pos[1],m.pos[2]};
                    }
                }
            }
            entities.SetVehicle(eid,known?vehicle:0);return true;}
        case 0x1c:{auto eid=in.Var();std::vector<java::Metadata> meta;if(!java::ReadMetadata(in,meta))return false;ApplyJavaMetadata(eid,meta);return true;}
        case 0x1d:{auto eid=in.Var();auto effect=in.U8();const int amp=static_cast<int8_t>(in.U8());const auto duration=static_cast<int32_t>(in.Var());bool particles=in.U8()!=0;if(!in.ok)return false;if(eid==runtimeId){std::lock_guard lock(statusMutex);std::erase_if(activeEffects,[&](const auto& e){return e.id==effect;});activeEffects.push_back({effect,amp,duration,static_cast<uint64_t>(authTick),false,particles});}return true;}
        case 0x1e:{auto eid=in.Var();auto effect=in.U8();if(in.ok&&eid==runtimeId){std::lock_guard lock(statusMutex);std::erase_if(activeEffects,[&](const auto& e){return e.id==effect;});}return in.ok;}
        case 0x1f:{float progress=in.F32();auto level=static_cast<int32_t>(in.Var());in.Var();if(!in.ok)return false;if(!std::isfinite(progress))progress=0;std::lock_guard lock(statusMutex);vitals.level=level;vitals.xpProgress=progress;return true;}
        case 0x20:{auto eid=in.Var();auto count=in.U32();if(!in.ok||count>in.Remaining()/10)return false;for(uint32_t i=0;i<count;i++){
            auto name=in.String(64*4);double base=in.F64();auto n=in.Var();if(!in.ok||n>in.Remaining()/25)return false;
            std::array<double,3> sum{};double mult=1,sprintMult=1;for(uint32_t j=0;j<n;j++){auto uuid=HexUuid(in.Raw(16));double amount=in.F64();auto op=in.U8();if(!in.ok||op>2)return false; // AttributeModifier rejects other operations.
                if(eid==runtimeId&&name=="generic.movementSpeed"&&uuid=="662a6b8d-da3e-4c1c-8813-96ea6097278d"&&op==2){sprintMult=1+amount;continue;}
                if(op==2)mult*=1+amount;else sum[op]+=amount;}
            double value=java::AttributeValue(base,sum,mult);if(!std::isfinite(value))continue;
            if(eid==runtimeId&&name=="generic.movementSpeed"){std::lock_guard lock(attrMutex);if(std::isfinite(sprintMult)){javaMovementAttribute={value,sprintMult};ownAttributes["minecraft:movement"]=static_cast<float>(std::clamp(value,0.0,1024.0));}}
            else if(eid==runtimeId&&name=="generic.maxHealth"){std::lock_guard lock(statusMutex);vitals.maxHealth=static_cast<float>(std::clamp(value,1.0,1024.0));}
            else if(name=="generic.maxHealth")entities.SetAttribute(eid,"minecraft:health",0,static_cast<float>(std::clamp(value,1.0,1024.0)),static_cast<float>(std::clamp(value,1.0,1024.0)));
        }return in.ok;}
        case 0x21:{int x=static_cast<int32_t>(in.U32()),z=static_cast<int32_t>(in.U32());bool full=in.U8()!=0;uint16_t mask=in.U16();auto data=in.Array();if(!in.ok)return false;
            if(!SaneColumn(x,z))return true;
            if(full&&mask==0){netLevel.RemoveChunk(x,z);blockEntities.RemoveChunk(x,z);RefreshJavaColumnBorder(x,z);return true;} // doPreChunk(x, z, false)
            // Chunk.fillChunk reads only the bytes it needs; a short array fails in the
            // scheduled task without closing the connection.
            const auto expected=java::ColumnBytes(mask,javaSkyLight,full);
            if(data.size()<expected){Log("java","ignored short chunk {},{} ({} of {} bytes)",x,z,data.size(),expected);return true;}
            java::Reader col{data.first(expected)};JavaColumn(col,x,z,mask,javaSkyLight,full);return true;}
        case 0x22:{int cx=static_cast<int32_t>(in.U32()),cz=static_cast<int32_t>(in.U32());uint32_t n=in.Var();if(!in.ok||n>in.Remaining()/3)return false;if(!SaneColumn(cx,cz)){in.Raw(in.Remaining());return true;}for(uint32_t i=0;i<n;i++){auto pos=in.U16();auto block=in.Var();if(!in.ok)return false;if(block<=65535)SetJavaWorldBlock(cx*16+(pos>>12),(pos&255),cz*16+((pos>>8)&15),static_cast<uint16_t>(block));}return true;}
        case 0x23:{int x,y,z;in.Position(x,y,z);auto b=in.Var();if(!in.ok)return false;if(b<=65535)SetJavaWorldBlock(x,y,z,static_cast<uint16_t>(b));return true;}
        case 0x24:{java::BlockAction action;if(!java::ReadBlockAction(in,action))return false;
            if(action.y<0||action.y>255)return true;
            if(action.ChestLid())blockEntities.SetLidOpen(action.x,action.y,action.z,action.value>0);
            if(action.block==25&&action.value<25){
                static constexpr const char* instruments[]={"note.harp","note.bd","note.snare","note.hat","note.bass"};
                SoundRequest r;r.name=instruments[std::min<size_t>(action.action,4)];r.x=action.x+.5f;r.y=action.y+.5f;r.z=action.z+.5f;
                r.volume=3;r.pitch=std::pow(2.f,(int(action.value)-12)/12.f);r.serverInitiated=true;PushSound(std::move(r));
                java::ParticleBurst burst;burst.id=23;burst.position={action.x+.5f,action.y+1.2f,action.z+.5f};burst.offset[0]=action.value/24.f;burst.speed=1;
                ParticleEvent event;event.javaBurst=burst;PushParticle(std::move(event));
            }return true;}
        case 0x25:{
            java::BlockBreakAnimation animation;if(!java::ReadBreakAnimation(in,animation))return false;
            if(animation.entity==runtimeId)return true;
            std::lock_guard lock(crackMutex);
            std::erase_if(crackStates,[&](const CrackState& c){return c.javaBreaker==animation.entity;});
            if(!animation.Clear()&&animation.y>=0&&animation.y<256&&crackStates.size()<1024){
                CrackState c{};c.x=animation.x;c.y=animation.y;c.z=animation.z;
                c.javaBreaker=animation.entity;c.javaStage=animation.stage;c.since=std::chrono::steady_clock::now();
                crackStates.push_back(c);
            }return true;}
        case 0x26:{bool sky=in.U8()!=0;uint32_t n=in.Var();if(!in.ok||n>in.Remaining()/10)return false;std::vector<java::ChunkColumn> cols(n);for(auto& c:cols){c.x=static_cast<int32_t>(in.U32());c.z=static_cast<int32_t>(in.U32());c.mask=in.U16();}size_t expected=0;for(auto& c:cols){if(!SaneColumn(c.x,c.z))return false;expected+=java::ColumnBytes(c.mask,sky,true);}if(!in.ok||in.Remaining()!=expected)return false;for(auto& c:cols)if(!JavaColumn(in,c.x,c.z,c.mask,sky,true))return false;return in.ok&&in.Remaining()==0;}
        case 0x27:{ // S27: Explosion.doExplosionB(true) clears the listed cells, then the motion is added.
            float x=in.F32(),y=in.F32(),z=in.F32(),radius=in.F32();auto n=in.U32();
            if(!in.ok||in.Remaining()<12||n>(in.Remaining()-12)/3)return false;
            const bool finite=std::isfinite(x)&&std::isfinite(y)&&std::isfinite(z)&&std::abs(x)<3.0e7f&&std::abs(y)<3.0e7f&&std::abs(z)<3.0e7f;
            const int bx=finite?static_cast<int>(x):0,by=finite?static_cast<int>(y):0,bz=finite?static_cast<int>(z):0;
            for(uint32_t i=0;i<n;i++){int dx=static_cast<int8_t>(in.U8()),dy=static_cast<int8_t>(in.U8()),dz=static_cast<int8_t>(in.U8());if(finite)SetJavaWorldBlock(bx+dx,by+dy,bz+dz,0);}
            ServerMotion motion;motion.hasVelocity=true;motion.javaAddVelocity=true;bool valid=true;for(auto& v:motion.javaVelocity){v=in.F32();valid&=std::isfinite(v);}
            if(!in.ok)return false;
            if(valid)QueueServerMotion(motion);
            if(finite){
                SoundRequest boom;boom.name="random.explode";boom.x=x;boom.y=y;boom.z=z;boom.volume=4;boom.pitch=.7f;boom.serverInitiated=true;PushSound(std::move(boom));
                java::ParticleBurst burst;burst.id=(radius>=2&&std::isfinite(radius))?2:1;burst.position={x,y,z};burst.count=1;
                ParticleEvent event;event.javaBurst=burst;PushParticle(std::move(event));
            }
            return true;}
        case 0x28:{java::WorldEffect effect;if(!java::ReadWorldEffect(in,effect))return false;
            auto sound=[&](const char* name,float volume=1,float pitch=1){SoundRequest r;r.name=name;r.x=effect.x+.5f;r.y=effect.y+.5f;r.z=effect.z+.5f;r.volume=volume;r.pitch=pitch;r.global=effect.global;r.serverInitiated=true;r.bypassListenerRangeCheck=effect.global;PushSound(std::move(r));};
            auto particle=[&](uint32_t id,uint32_t count,float spread){ParticleEvent e;java::ParticleBurst p;p.id=id;p.position={effect.x+.5f,effect.y+.5f,effect.z+.5f};p.offset={spread,spread,spread};p.count=count;p.speed=.1f;e.javaBurst=p;PushParticle(std::move(e));};
            switch(effect.id){
                case 1000:sound("random.click");break;case 1001:sound("random.click",1,1.2f);break;
                case 1002:sound("random.bow");break;case 1003:sound("random.door_open");break;
                case 1004:sound("random.fizz",.5f);break;case 1006:sound("random.door_close");break;
                case 1007:sound("mob.ghast.charge");break;case 1008:sound("mob.ghast.fireball");break;
                case 1009:sound("mob.ghast.fireball");break;case 1010:sound("mob.zombie.wood");break;
                case 1011:sound("mob.zombie.metal");break;case 1012:sound("mob.zombie.woodbreak");break;
                case 1014:sound("mob.wither.shoot");break;case 1015:sound("mob.bat.takeoff");break;
                case 1020:sound("random.anvil_break");break;case 1021:sound("random.anvil_use");break;case 1022:sound("random.anvil_land");break;
                case 2000:particle(11,10,.2f);break;
                case 2001:{auto runtime=blockPalette.RuntimeId(JavaBlock(effect.BreakState()));ParticleEvent e;e.event=2001;e.x=effect.x;e.y=effect.y;e.z=effect.z;e.data=runtime;PushParticle(std::move(e));
                    SoundRequest r;r.kind=SoundRequest::Kind::Level;r.name="break";r.x=effect.x+.5f;r.y=effect.y+.5f;r.z=effect.z+.5f;r.extra=runtime;PushSound(std::move(r));break;}
                case 2002:sound("random.glass");particle(15,32,.3f);break;
                case 2003:particle(24,40,.5f);break;case 2004:particle(11,20,.4f);particle(26,20,.4f);break;
                case 2005:particle(21,15,.5f);break;
                default:break;
            }return true;}
        case 0x29:{
            java::NamedSound sound;if(!java::ReadNamedSound(in,sound))return false;
            if(!std::isfinite(sound.volume)||sound.volume<=0)return true;
            SoundRequest r;r.name=std::move(sound.name);r.x=float(sound.x);r.y=float(sound.y);r.z=float(sound.z);
            r.volume=sound.volume;r.pitch=sound.pitch;r.serverInitiated=true;PushSound(std::move(r));return true;}
        case 0x2a:{java::ParticleBurst burst;if(!java::ReadParticleBurst(in,burst))return false;
            if(!burst.Finite()||!burst.SpawnCount())return true;
            ParticleEvent event;if(burst.IsBlock())event.data=JavaBlock(burst.BlockState());event.javaBurst=burst;PushParticle(std::move(event));return true;}
        case 0x2b:{auto reason=in.U8();float value=in.F32();if(!in.ok)return false;
            // NetHandlerPlayClient.handleChangeGameState.
            if(reason==0)PushJavaChat(java::ReadRichChat(R"({"translate":"tile.bed.notValid"})"));
            else if(reason==1)rainTarget=1;else if(reason==2)rainTarget=0; // 1: WorldInfo.setRaining(true), 2: false
            else if(reason==3){const int m=std::isfinite(value)?static_cast<int>(std::floor(value+0.5f)):0;JavaApplyGameType(m==3?6:(m>=0&&m<=2?m:0));} // MathHelper.floor_float(f + 0.5F)
            else if(reason==4)creditsRequested=true; // GuiWinGame; C16 PERFORM_RESPAWN when it closes.
            else if(reason==6){SoundRequest r;r.name="random.successful_hit";r.x=float(javaPosition[0]);r.y=float(javaPosition[1]+1.62);r.z=float(javaPosition[2]);r.volume=.18f;r.pitch=.45f;r.serverInitiated=true;PushSound(std::move(r));}
            else if(reason==7&&std::isfinite(value))rainTarget=std::clamp(value,0.f,1.f);else if(reason==8&&std::isfinite(value))thunderTarget=std::clamp(value,0.f,1.f);
            else if(reason==10){SoundRequest r;r.name="mob.guardian.curse";r.x=float(javaPosition[0]);r.y=float(javaPosition[1]);r.z=float(javaPosition[2]);r.volume=1;r.pitch=1;r.serverInitiated=true;PushSound(std::move(r));}
            return true;}
        case 0x2c:{auto eid=in.Var();auto kind=in.U8();auto pos=EntityPosition(in);if(!in.ok||in.Remaining())return false;
            if(kind==1){if(javaLightning.size()>=128){entities.RemoveRuntime(javaLightning.begin()->first);javaLightning.erase(javaLightning.begin());}
                entities.AddEntity(eid,eid,"minecraft:lightning_bolt",pos,0,0,0,0,1,0,0,0,true);
                javaLightning[eid]=std::chrono::steady_clock::now()+std::chrono::milliseconds(800);
                SoundRequest thunder;thunder.name="ambient.weather.thunder";thunder.x=float(pos.x);thunder.y=float(pos.y);thunder.z=float(pos.z);thunder.volume=8;thunder.serverInitiated=true;PushSound(thunder);
                thunder.name="random.explode";thunder.volume=2;PushSound(thunder);}return true;}
        case 0x2d:case 0x2e:case 0x2f:case 0x30:case 0x31:case 0x32:return JavaWindowPacket(id,in);
        case 0x33:{java::SignUpdate sign;if(!java::ReadSignUpdate(in,sign))return false;
            std::string text;for(size_t i=0;i<sign.lines.size();++i){if(i)text+='\n';text+=Chat(sign.lines[i]);}
            auto nbt=json::Value::MakeObject();nbt.Set("id",json::Value("Sign"));nbt.Set("Text",json::Value(std::move(text)));blockEntities.Set(sign.x,sign.y,sign.z,nbt);return true;}
        case 0x34:{java::MapPatch patch;if(!java::ReadMapPatch(in,patch)){if(!in.ok)return false;in.Raw(in.Remaining());return in.ok;}
            std::lock_guard lock(worldExtraMutex);if(maps.size()>=256&&!maps.contains(patch.id))maps.erase(maps.begin());
            auto& m=maps[patch.id];m.javaScale=patch.scale;m.javaIcons=std::move(patch.icons);
            if(patch.width){if(m.pixels.empty())m.pixels.resize(16384);for(int yy=0;yy<patch.height;yy++)for(int xx=0;xx<patch.width;xx++){
                int x=patch.x+xx,y=patch.y+yy;m.pixels[y*128+x]=java::MapArgb(patch.pixels[yy*patch.width+xx],x,y);}}
            ++m.revision;return true;}
        case 0x35:{int x,y,z;in.Position(x,y,z);auto action=in.U8();json::Value nbt;
            if(!java::ReadJavaNbt(in,nbt)||in.Remaining())return false;
            if(y<0||y>255)return true;
            if(nbt.IsNull()){blockEntities.Remove(x,y,z);return true;}
            if(!nbt.Has("id")){static constexpr const char* ids[]={"","MobSpawner","Control","Beacon","Skull","FlowerPot","Banner"};if(action<7)nbt.Set("id",json::Value(ids[action]));}
            if(action==4){
                if(const auto* rotation=nbt.Find("Rot"))nbt.Set("Rotation",json::Value(double(static_cast<int>(rotation->NumberOr(0))&15)*22.5));
                static constexpr const char* names[]={"minecraft:skeleton_skull","minecraft:wither_skeleton_skull","minecraft:zombie_head","minecraft:player_head","minecraft:creeper_head"};
                const auto* kind=nbt.Find("SkullType");const int type=kind?static_cast<int>(kind->NumberOr(0)):0;
                if(auto raw=netLevel.GetJavaBlock(x,y,z);raw&&(*raw>>4)==144&&type>=0&&type<5){
                    auto& palette=blockPalette;const int face=std::clamp(int(*raw&7),1,5);
                    if(auto hash=palette.FindHashMatching(names[type],{{"facing_direction",std::to_string(face)}}))netLevel.SetJavaAppearance(x,y,z,palette.Intern(hash));
                }
            }
            blockEntities.Set(x,y,z,nbt);return true;}
        case 0x36:{int x,y,z;in.Position(x,y,z);if(!in.ok||in.Remaining())return false;if(y>=0&&y<256)QueueSignEditor(x,y,z,true);return true;}
        case 0x37:{in.Raw(in.Remaining());return in.ok;}
        case 0x38:{auto action=in.Var(),count=in.Var();if(!in.ok||action>4||count>in.Remaining()/16)return false;std::lock_guard lock(tabMutex);
            for(uint32_t i=0;i<count;i++){
                auto uuid=HexUuid(in.Raw(16));auto found=std::find_if(tabPlayers.begin(),tabPlayers.end(),[&](const auto& p){return p.uuid==uuid;});
                if(action==0){
                    auto name=in.String(16*4);auto n=in.Var();if(!in.ok||n>in.Remaining()/3)return false;
                    java::Textures textures; textures.slim=java::DefaultSlim(uuid);
                    for(uint32_t j=0;j<n;j++){auto property=in.String();auto value=in.String();if(in.U8())in.String();
                        if(property=="textures")textures=java::ParseTextures(value,uuid);}
                    int mode=static_cast<int>(in.Var());int latency=static_cast<int32_t>(in.Var());std::optional<std::string> display;if(in.U8())display=Chat(in.String());if(!in.ok)return false;
                    if(found==tabPlayers.end()){TabPlayer p;p.uuid=uuid;p.name=name;p.javaGameMode=mode;p.javaLatency=latency;p.javaDisplayName=display;tabPlayers.push_back(std::move(p));}
                    else{found->name=name;found->javaGameMode=mode;found->javaLatency=latency;found->javaDisplayName=display;}
                    entities.SetJavaPlayerInfo(uuid,name,mode);
                    if(uuid==playerUuid&&textures.Empty()&&javaOwnTextures)textures=*javaOwnTextures;
                    QueueJavaSkin(uuid,textures);
                }else if(action==1){int mode=static_cast<int>(in.Var());if(found!=tabPlayers.end()){found->javaGameMode=mode;entities.SetJavaPlayerInfo(uuid,found->name,mode);}}
                else if(action==2){auto latency=static_cast<int32_t>(in.Var());if(found!=tabPlayers.end())found->javaLatency=latency;}else if(action==3){std::optional<std::string> display;if(in.U8())display=Chat(in.String());if(found!=tabPlayers.end())found->javaDisplayName=std::move(display);}
                else if(found!=tabPlayers.end())tabPlayers.erase(found);
                if(!in.ok)return false;
            }return true;}
        case 0x39:{uint8_t f=in.U8();float fly=in.F32(),walk=in.F32();if(!in.ok)return false;
            javaInvulnerable=(f&1)!=0;isFlying=(f&2)!=0;mayFly=(f&4)!=0;instabuild=(f&8)!=0;
            if(std::isfinite(fly))flySpeed=fly;if(std::isfinite(walk))walkSpeed=walk;++abilitiesSeq;return true;}
        case 0x3a:{std::vector<std::string> values;if(!java::ReadStringList(in,values))return false;
            std::lock_guard lock(worldExtraMutex);if(javaCompletionPending){javaCompletion=std::pair{std::move(*javaCompletionPending),std::move(values)};javaCompletionPending.reset();}return true;}
        case 0x3b:{auto name=in.String(16*4);auto mode=in.U8();std::string display;if(mode==0||mode==2){display=in.String(32*4);in.String(16*4);}if(!in.ok)return false;
            std::lock_guard lock(serverUiMutex);const bool exists=objectives.contains(name);
            if(mode==1&&exists){objectives.erase(name);std::erase_if(scoreValues,[&](const auto& p){return p.first.objective==name;});if(sidebarObjective==name)sidebarObjective.clear();for(auto& slot:javaDisplayObjectives)if(slot==name)slot.clear();}
            else if(mode==0&&!exists)objectives[name]={name,display,1};
            else if(mode==2&&exists)objectives[name].display=display;
            scoreboardCache.Invalidate();return true;}
        case 0x3c:{auto name=in.String();auto action=in.Var();auto objective=in.String(64);int32_t score=0;if(action==0)score=static_cast<int32_t>(in.Var());else if(action!=1)return false;if(!in.ok)return false;std::lock_guard lock(serverUiMutex);auto [it,inserted]=javaScoreIds.try_emplace(name,static_cast<int64_t>(javaScoreIds.size()+1));if(action==0)scoreValues[{objective,it->second}]={name,score,0};else std::erase_if(scoreValues,[&](const auto& p){return p.first.id==it->second&&(objective.empty()||p.first.objective==objective);});scoreboardCache.Invalidate();return true;}
        case 0x3d:{auto slot=in.U8();auto name=in.String(16*4);if(!in.ok)return false;if(slot>=javaDisplayObjectives.size())return true;
            std::lock_guard lock(serverUiMutex);javaDisplayObjectives[slot]=objectives.contains(name)?name:std::string{};sidebarObjective=javaDisplayObjectives[1];scoreboardCache.Invalidate();return true;}
        case 0x3e:{
            java::TeamUpdate update;std::string_view reason;const auto bytes=in.Remaining();
            if(!java::ConsumeTeamPacket(in,update,reason)){
                // This packet is independently framed; an invalid cosmetic update must
                // not disconnect the player or corrupt subsequent movement packets.
                const auto now=std::chrono::steady_clock::now();
                if(javaTeamWarningAt.time_since_epoch().count()==0||now-javaTeamWarningAt>=std::chrono::seconds(5)){
                    Log("java", "ignored scoreboard team update (0x3e, {} bytes): {}",bytes,reason);
                    javaTeamWarningAt=now;
                }
                return in.ok;
            }
            std::lock_guard lock(serverUiMutex);javaTeams.Apply(update);scoreboardCache.Invalidate();return true;}
        case 0x3f:{auto channel=in.String(80);if(!in.ok)return false;
            if(channel=="MC|Brand"||channel=="REGISTER"||channel=="UNREGISTER"){std::lock_guard lock(worldExtraMutex);return javaPlugins.Read(channel,in);}
            if(channel=="MC|TrList"||channel=="MC|BOpen")return JavaCustomPayload(channel,in);
            auto data=in.Raw(in.Remaining());if(channel.starts_with("perlin:")){std::lock_guard lock(scriptMutex);scriptMessages.Push(channel,std::string_view(reinterpret_cast<const char*>(data.data()),data.size()));}
            // Unknown extension channels have no vanilla consumer and must not terminate the session.
            return in.ok;}
        case 0x43:{auto target=in.Var();if(!in.ok||in.Remaining())return false;
            if(target==runtimeId){javaCameraEntity=0;return true;}
            entity::Entity e;if(entities.Find(target,e))javaCameraEntity=target;return true;}
        case 0x44:{std::lock_guard lock(worldExtraMutex);return javaBorder.Read(in,java::WorldBorder::Clock::now());}
        case 0x45:{auto action=in.Var();std::string text;int a=0,b=0,c=0;if(action<2)text=Chat(in.String());else if(action==2){a=static_cast<int32_t>(in.U32());b=static_cast<int32_t>(in.U32());c=static_cast<int32_t>(in.U32());}else if(action>4)return false;if(!in.ok)return false;std::lock_guard lock(statusMutex);auto now=TitleText::Clock::now();if(action==0)titleText.SetTitle(text,now);else if(action==1)titleText.SetSubtitle(text,now);else if(action==2)titleText.Durations(a,b,c,now);else if(action==3)titleText.Clear(now);else titleText.Reset(now);return true;}
        case 0x47:{auto header=Chat(in.String());auto footer=Chat(in.String());if(!in.ok||in.Remaining())return false;std::lock_guard lock(tabMutex);javaTabHeader=std::move(header);javaTabFooter=std::move(footer);return true;}
        case 0x48:{ // NetHandlerPlayClient.handleResourcePack.
            auto url=in.String(32767*4);auto hash=in.String(40*4);if(!in.ok)return false;JavaResourcePack(url,hash);return true;}
        case 0x40:{auto reason=Chat(in.String());if(!in.ok)return false;SetDisconnectInfo(-1,reason,false);FailConnect(reason);javaConnection->Close();return true;}
        case 0x41:{auto difficulty=in.U8();if(!in.ok)return false;std::lock_guard lock(worldMutex);world.difficulty=std::clamp<int>(difficulty,0,3);return true;}
        case 0x42:{java::CombatEvent combat;if(!combat.Read(in))return false;
            if(combat.action==2&&combat.player==runtimeId){std::lock_guard lock(deathMutex);deathCause=Chat(combat.message);}
            std::lock_guard lock(worldExtraMutex);javaCombat=std::move(combat);return true;}
        case 0x49:{auto eid=in.Var();json::Value nbt;if(!java::ReadJavaNbt(in,nbt)||in.Remaining())return false;
            if(nbt.IsObject()){auto text=nbt.Dump();if(text.size()<=65536)entities.SetPropertyText(eid,"java:nbt",text);
                if(auto* name=nbt.Find("CustomName");name&&name->IsString())entities.SetNameTag(eid,name->string);
                if(auto* health=nbt.Find("Health");health&&health->IsNumber()&&std::isfinite(health->number)&&health->number>=0&&health->number<=1e6){if(eid==runtimeId){std::lock_guard lock(statusMutex);vitals.health=float(health->number);}else entities.SetHealth(eid,float(health->number));}
                if(auto* visible=nbt.Find("CustomNameVisible");visible&&visible->IsNumber())entities.SetAlwaysShowNameTag(eid,visible->number!=0);
                if(auto* fuse=nbt.Find("Fuse");fuse&&fuse->IsNumber()&&fuse->number>=0&&fuse->number<=32767)entities.SetFuseLength(eid,int(fuse->number));}
            return true;}
        default:return false;
        }
    }
}
