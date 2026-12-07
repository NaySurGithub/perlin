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
        glm::dvec3 EntityVelocity(java::Reader& in){double x=static_cast<int16_t>(in.U16())/8000.0,y=static_cast<int16_t>(in.U16())/8000.0,z=static_cast<int16_t>(in.U16())/8000.0;return {x,y,z};}
        std::string HexUuid(std::span<const uint8_t> b) {
            static constexpr char hex[]="0123456789abcdef";std::string s;
            for(size_t i=0;i<b.size();i++){if(i==4||i==6||i==8||i==10)s+='-';s+=hex[b[i]>>4];s+=hex[b[i]&15];}return s;
        }
    }
    bool GameSession::ConnectJava(const std::string& host,uint16_t port){
        if(Cancelled())return false;
        if(!java::ExperimentEnabled()){FailConnect("Java Edition experiment is disabled");return false;}
        if(!javaAuthorize&&!java::Loopback(host)){FailConnect("Select a verified Java Account before joining a remote Java server. Offline accounts are for local testing.");return false;}
        javaConnection=std::make_unique<java::Connection>();
        serverAddress=host+":"+std::to_string(port);lastHost=host;lastPort=port;gameVersion="1.8.9";serverProtocol=java::kProtocol;
        grantedRadius=chunkRadius;javaJoined=false;javaSkyLight=true;ResetJavaPlayExtras(true);
        javaSkinRequests.clear();javaSkinQueue.clear();javaSkinCache.clear();
        {std::lock_guard lock(crackMutex);crackStates.clear();}
        {std::lock_guard lock(tabMutex);tabPlayers.clear();javaTabHeader.clear();javaTabFooter.clear();}
        javaBlocksKnown.fill(false);javaAppearanceCache.clear();javaMovement={};javaPosition={};javaSentSprint=javaSentSneak=false;javaScoreIds.clear();javaTeamWarningAt={};{std::lock_guard lock(serverUiMutex);javaTeams.Clear();javaDisplayObjectives={};objectives.clear();scoreValues.clear();sidebarObjective.clear();scoreboardCache.Invalidate();}{std::lock_guard lock(statusMutex);javaInventory={};javaSlotViewCache={};ResetJavaWindowLocked();javaServerClosed=false;}BlockPalette::Instance().SetSequential(false);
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
        java::Writer p;p.String(text);p.U8(0);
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
        auto& palette=BlockPalette::Instance();const auto name=java::LegacyBlock(value);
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
            auto& palette=BlockPalette::Instance();auto hash=palette.FindHashMatching(appearance.first,appearance.second);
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
    bool GameSession::SendJavaMove(const movement::MoveInput& input) {
        if(!Initialized()||!movement::ValidMoveInput(input))return false;
        java::PositionLook next;
        next.position=input.javaPosition.value_or(std::array<double,3>{input.position[0],input.position[1],input.position[2]});
        for(auto c:next.position)if(!std::isfinite(c)||std::abs(c)>=33554432.0)return false;
        next.yaw=input.yaw;next.pitch=input.pitch;
        const auto has=[&](uint32_t flag){return std::ranges::find(input.flags,flag)!=input.flags.end();};
        auto action=[&](uint32_t kind){java::Writer p;p.Var(static_cast<uint32_t>(runtimeId));p.Var(kind);p.Var(0);return SendJava(0x0b,p);};
        const bool sprint=has(20)||has(25),sneak=has(8)||has(27);
        if(sprint!=javaSentSprint){if(!action(sprint?3:4))return false;javaSentSprint=sprint;}
        if(sneak!=javaSentSneak){if(!action(sneak?0:1))return false;javaSentSneak=sneak;}
        if(javaCameraEntity.load())return true; // Only sneak/sprint actions while spectating another entity.
        if(has(InputFlag::StartFlying)||has(InputFlag::StopFlying)){
            const bool fly=has(InputFlag::StartFlying)&&mayFly;
            java::Writer p;p.U8((Spectator()||instabuild?1:0)|(fly?2:0)|(mayFly?4:0)|(instabuild?8:0));p.F32(flySpeed);p.F32(walkSpeed);
            if(!SendJava(0x13,p))return false;isFlying=fly;++abilitiesSeq;
        }
        java::Writer p;auto encoder=javaMovement;const uint32_t id=encoder.Encode(next,input.onGround,p);
        if(!SendJava(id,p))return false;
        javaMovement=encoder;javaPosition=next.position;SetPose(input.position[0],input.position[1],input.position[2],input.yaw,input.pitch);pose.onGround=input.onGround;
        ++authTick;++movePacketsSent;
        if(input.hasBlockAction)SendJavaDig(input.blockAction.action,input.blockAction.x,input.blockAction.y,input.blockAction.z,input.blockAction.face);
        return true;
    }
    bool GameSession::SendJavaDig(uint32_t action,int x,int y,int z,int face){
        if(action==18||action==26||action==27)return true;
        if(action>2||y<0||y>255||face<0||face>5)return false;
        java::Writer p;p.U8(static_cast<uint8_t>(action));p.Position(x,y,z);p.U8(static_cast<uint8_t>(face));return SendJava(0x07,p);
    }
    GameSession::ItemStackInfo GameSession::JavaItemView(const java::Slot& item){
        ItemStackInfo view;
        if(java::Empty(item))return view;
        view.name=java::ItemName(item.id,item.damage);view.count=item.count;view.aux=item.damage;view.damage=item.damage;view.networkId=item.id;
        if(item.id==355)view.aux=14; // Java 1.8 beds are red; preserve wire slot metadata separately.
        if(item.id>0&&item.id<=197)view.blockRuntimeId=static_cast<uint32_t>(BlockPalette::Instance().RuntimeId(JavaBlock(static_cast<uint16_t>((item.id<<4)|(item.damage&15)))));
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
    bool GameSession::OpenJavaInventory(){
        std::lock_guard lock(statusMutex);if(javaInventory.window)return true;
        inventoryOpen=true;javaServerClosed=false;return true;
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
            auto clicked=javaInventory.Click(click.slot,click.button,click.mode);
            const uint16_t action=static_cast<uint16_t>(javaInventory.action+1);
            auto p=javaInventory.ClickPacket(click.slot,click.button,click.mode,clicked,action);
            if(!SendJava(0x0e,p)){javaClicks.clear();javaCloseWanted=true;break;}
            javaInventory.action=action;
            if(javaPendingClicks.empty())javaClickAt=now;
            javaPendingClicks.push_back(action);changed=true;
        }
        if(changed)SyncJavaInventoryLocked();
    }
    bool GameSession::JavaWindowPacket(uint32_t id,java::Reader& in){
        if(id==0x2d){
            auto window=in.U8();auto type=in.String(128);auto title=Chat(in.String());int count=in.U8();
            if(type=="EntityHorse")in.U32();
            if(!in.ok||!window)return false;
            auto spec=java::DescribeWindow(type,count);
            if(!spec){java::Writer p;p.U8(window);SendJava(0x0d,p);return true;}
            std::lock_guard lock(statusMutex);ResetJavaWindowLocked();javaInventory.Open(window,*spec);inventoryOpen=true;javaServerClosed=false;inventoryWindow=window;
            workbenchOpen=spec->kind==java::WindowKind::Workbench;workbenchJustOpened=workbenchOpen;
            inventory.chestOpen=!workbenchOpen;inventory.chestFitRows=true;inventory.chestSlots=workbenchOpen?0:spec->slots;inventory.chestTitle=std::move(title);
            inventory.furnaceKind=spec->kind==java::WindowKind::Furnace?0:-1;
            chestWindow=workbenchOpen?-1:window;chestJustOpened=!workbenchOpen;
            inventoryWindowType=workbenchOpen?proto::WindowType::Workbench:inventory.furnaceKind>=0?proto::WindowType::Furnace:proto::WindowType::Container;
            SyncJavaInventoryLocked();return true;
        }
        if(id==0x2e){auto window=in.U8();if(!in.ok)return false;std::lock_guard lock(statusMutex);if(window==javaInventory.window){ResetJavaWindowLocked();javaServerClosed=true;}return true;}
        if(id==0x2f){
            int window=static_cast<int8_t>(in.U8());if(window<-2)window+=256;
            int slot=static_cast<int16_t>(in.U16());java::Slot item;if(!java::ReadSlot(in,item))return false;
            std::lock_guard lock(statusMutex);if(javaInventory.Set(window,slot,std::move(item))){if(window==-1&&slot==-1)javaAwaitCursorSync=false;SyncJavaInventoryLocked();}return true;
        }
        if(id==0x30){
            uint8_t window=in.U8();uint16_t count=in.U16();if(count>512)return false;
            std::vector<java::Slot> slots(count);for(auto& item:slots)if(!java::ReadSlot(in,item))return false;
            std::lock_guard lock(statusMutex);if(javaInventory.SetAll(window,std::move(slots))){if(window==javaInventory.window)javaAwaitWindowSync=false;SyncJavaInventoryLocked();}return true;
        }
        if(id==0x31){auto window=in.U8();auto key=in.U16();auto value=static_cast<int16_t>(in.U16());if(!in.ok)return false;
            std::lock_guard lock(statusMutex);if(window==javaInventory.window&&key<4)javaInventory.property[key]=value;return true;}
        if(id==0x32){auto window=in.U8();auto action=in.U16();bool accepted=in.U8()!=0;if(!in.ok)return false;
            std::lock_guard lock(statusMutex);if(window!=javaInventory.window)return true;
            if(!accepted){java::Writer ack;ack.U8(window);ack.U16(action);ack.U8(1);if(!SendJava(0x0f,ack))return false;
                javaClicks.clear();javaPendingClicks.clear();javaAwaitWindowSync=javaAwaitCursorSync=true;javaClickAt=std::chrono::steady_clock::now();}
            else if(std::erase(javaPendingClicks,action))javaClickAt=std::chrono::steady_clock::now();return true;
        }
        return true;
    }
    bool GameSession::SendJavaPlace(int x,int y,int z,int face,const float click[3]){
        if(face<0||(face>5&&face!=255))return false;
        java::Writer p;p.Position(x,y,z);p.U8(static_cast<uint8_t>(face));
        {std::lock_guard lock(statusMutex);const auto& slot=javaInventory.player[36+std::clamp(inventory.selected,0,8)];java::WriteSlot(p,slot);}
        for(int i=0;i<3;i++)p.U8(static_cast<uint8_t>(std::isfinite(click[i])?std::clamp(click[i]*16.0f,0.0f,16.0f):0));
        return SendJava(0x08,p);
    }
    std::optional<std::string> GameSession::JavaNameTag(const entity::Entity& e,bool pointed,bool near) const {
        if(e.spectator||e.isItem||e.dying||e.scale<=0)return std::nullopt;
        if(!e.isPlayer){
            if(e.nameTag.empty())return std::nullopt;
            const bool stand=e.type=="minecraft:armor_stand";
            const bool always=e.alwaysShowNameTag.value_or(false);
            if(!always&&(stand||!pointed||e.HiddenByMetadata()))return std::nullopt;
            return java::LegacyDisplayText(e.nameTag);
        }
        if(e.name.empty())return std::nullopt;
        std::lock_guard lock(serverUiMutex);
        if(!javaTeams.NameVisible(e.name,playerName,e.HiddenByMetadata()))return std::nullopt;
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
            if(m.index==0&&m.type==0){flags=(flags&~63ull)|(static_cast<uint8_t>(m.integer)&63);changed=true;}
            if(m.index==1&&m.type==1&&eid==runtimeId){std::lock_guard lock(statusMutex);vitals.air=std::max(0,m.integer);}
            if(m.index==2&&m.type==4&&(!e.isPlayer||!m.text.empty()))entities.SetNameTag(eid,m.text);
            if(m.index==3&&m.type==0)entities.SetAlwaysShowNameTag(eid,m.integer!=0);
            // Protocol 47 armor stands have independent small and marker bits.
            // Marker stands are point-sized, including for label placement and targeting.
            if(m.index==10&&m.type==0&&e.type=="minecraft:armor_stand") {
                const bool marker=(m.integer&0x10)!=0,small=(m.integer&1)!=0;
                entities.SetBoundingBox(eid,marker?0.f:small?.25f:.5f,marker?0.f:small?.9875f:1.975f);
            }
            if(m.index==10&&m.type==0&&e.isPlayer)entities.SetJavaSkinParts(eid,static_cast<uint8_t>(m.integer));
            if(m.index==6&&m.type==3){if(eid==runtimeId){std::lock_guard lock(statusMutex);vitals.health=std::max(0.f,m.real);}else entities.SetHealth(eid,m.real);}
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
                if(m.item.id<=197)block=static_cast<uint32_t>(BlockPalette::Instance().RuntimeId(JavaBlock(static_cast<uint16_t>((m.item.id<<4)|(m.item.damage&15)))));
                entities.AddItem(eid,eid,e.pos,name,m.item.count,m.item.damage,block,false);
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
            runtimeId=eid;uniqueId=eid;hardcore=(mode&8)!=0;gameType=(mode&7)==3?6:(mode&7);ApplyGameTypeAbilities(gameType);if(gameType==6){mayFly=true;isFlying=true;noClip=true;}javaSkyLight=dim==0;dimensionId=Dimension(dim);flatWorld=type=="flat";
            {std::lock_guard lock(worldMutex);world.known=true;world.difficulty=difficulty;world.worldGameMode=gameType;}
            playerName=javaConnection->Username();playerUuid=java::CanonicalUuid(javaConnection->UUID());entities.SetSelf(runtimeId,playerUuid);
            {std::lock_guard lock(tabMutex);auto textures=javaOwnTextures.value_or(java::Textures{});if(!javaOwnTextures)textures.slim=java::DefaultSlim(playerUuid);QueueJavaSkin(playerUuid,textures);}worldSerial=NextJavaWorld();javaJoined=true;
            java::Writer settings;settings.String("en_US");settings.U8(static_cast<uint8_t>(std::clamp(chunkRadius,2,16)));settings.U8(0);settings.U8(1);settings.U8(0x7f);SendJava(0x15,settings);
            java::Writer brand;brand.String("MC|Brand");brand.String("Perlin");SendJava(0x17,brand);
            return true;
        }
        case 0x02:{auto text=java::ReadRichChat(in.String());uint8_t where=in.U8();if(in.ok){if(where==2){std::lock_guard lock(statusMutex);titleText.SetAction(text.text,TitleText::Clock::now());}else PushJavaChat(std::move(text));}return in.ok;}
        case 0x03:{serverTick=in.U64();auto ticks=static_cast<int64_t>(in.U64());if(in.ok){NoteTime(ticks==INT64_MIN?0:std::abs(ticks));SetDayCycle(ticks>=0);}return in.ok;}
        case 0x05:{int x,y,z;in.Position(x,y,z);if(in.ok){worldSpawn[0]=x;worldSpawn[1]=y;worldSpawn[2]=z;haveWorldSpawn=true;}return in.ok;}
        case 0x06:{float health=in.F32();auto hunger=in.Var();float saturation=in.F32();if(!in.ok||!std::isfinite(health)||!std::isfinite(saturation))return false;{std::lock_guard lock(statusMutex);vitals.health=health;vitals.hunger=float(hunger);vitals.saturation=saturation;vitals.known=true;}if(health<=0){std::lock_guard lock(deathMutex);deathCause="";deathPending=true;}return true;}
        case 0x07:{{std::lock_guard lock(crackMutex);crackStates.clear();}int dim=static_cast<int32_t>(in.U32());auto difficulty=in.U8();auto mode=in.U8();in.String(64);if(!in.ok)return false;DropFormsForWorldChange();ResetJavaPlayExtras(false);if(dimensionId!=Dimension(dim)){netLevel.Clear();blockEntities.Clear();entities.Clear();entities.SetSelf(runtimeId,playerUuid);for(const auto& [uuid,texture]:javaSkinRequests){if(auto cached=javaSkinCache.find(SkinCacheKey(texture));cached!=javaSkinCache.end())entities.SetSkin(uuid,cached->second);}}serverMotions.clear();{std::lock_guard lock(statusMutex);const bool wasOpen=inventoryOpen;ResetJavaWindowLocked();javaServerClosed=wasOpen;activeEffects.clear();}pose={};javaMovement={};javaPosition={};javaSentSprint=javaSentSneak=false;initializedSent=false;gotSpawn=false;javaSkyLight=dim==0;dimensionId=Dimension(dim);gameType=mode==3?6:mode;ApplyGameTypeAbilities(gameType);if(gameType==6){mayFly=true;isFlying=true;noClip=true;}worldSerial=NextJavaWorld();{std::lock_guard lock(worldMutex);world.difficulty=difficulty;world.worldGameMode=gameType;}{std::lock_guard lock(deathMutex);deathPending=false;}return true;}
        case 0x08:{ // Relative flags are applied to the most recent double-precision client pose.
            java::PositionLook next,previous{javaPosition,pose.yaw,pose.pitch,0};
            if(!javaJoined||!java::ReadPositionLook(in,previous,next))return false;
            const auto [x,y,z]=next.position;const float yaw=next.yaw,pitch=next.pitch;
            const bool initial=!pose.known;javaPosition=next.position;
            pose={float(x),float(y),float(z),yaw,pitch,yaw,false,true};
            if(initial){startPos[0]=float(x);startPos[1]=float(y);startPos[2]=float(z);haveStartPos=true;}
            ServerMotion motion;motion.poseChanged=true;motion.teleport=true;motion.hasRotation=true;
            motion.pos[0]=x;motion.pos[1]=y;motion.pos[2]=z;motion.yaw=yaw;motion.pitch=pitch;motion.javaRelativeAxes=next.relative&7;
            QueueServerMotion(motion);
            java::Writer p;p.F64(x);p.F64(y);p.F64(z);p.F32(yaw);p.F32(pitch);p.U8(0);
            if(!SendJava(0x06,p))return false;javaMovement.Reset(next);
            gotSpawn=true;initializedSent=true;state=State::InGame;return true;
        }
        case 0x09:{uint8_t slot=in.U8();if(!in.ok||slot>8)return false;std::lock_guard lock(statusMutex);inventory.selected=slot;return true;}
        case 0x04:{auto eid=in.Var();int slot=static_cast<int16_t>(in.U16());java::Slot item;if(!java::ReadSlot(in,item))return false;auto name=java::ItemName(item.id,item.damage);if(slot==0)entities.SetHeld(eid,name,item.damage);else if(slot>=1&&slot<=4){auto details=java::DescribeSlot(item);entities.SetArmor(eid,4-slot,name,details.color,!details.enchants.empty());}return true;}
        case 0x0a:{auto eid=in.Var();int x,y,z;in.Position(x,y,z);if(!in.ok||in.Remaining()||y<0||y>255)return false;
            SetJavaSleeping(eid,true);
            const double bx=x+.5,by=y+.6875,bz=z+.5;
            if(eid==runtimeId){ServerMotion m;m.poseChanged=true;m.teleport=true;m.pos[0]=bx;m.pos[1]=by;m.pos[2]=bz;QueueServerMotion(m);javaPosition={bx,by,bz};}
            else{entity::Entity e;if(entities.Find(eid,e))entities.MoveJava(eid,{bx,by,bz},false,true,std::nullopt,std::nullopt,true);}return true;}
        case 0x0b:{auto eid=in.Var();auto action=in.U8();if(!in.ok)return false;if(action==0)entities.Swing(eid);else if(action==1){if(eid==runtimeId)NoteHurt();else entities.Hurt(eid);}else if(action==2)SetJavaSleeping(eid,false);return true;}
        case 0x0c:{auto eid=in.Var();auto uuid=HexUuid(in.Raw(16));auto pos=EntityPosition(in);float yaw=Angle(in.U8()),pitch=Angle(in.U8());auto item=static_cast<int16_t>(in.U16());std::vector<java::Metadata> meta;if(!java::ReadMetadata(in,meta))return false;std::string name;int mode=-1;{std::lock_guard lock(tabMutex);for(auto& p:tabPlayers)if(p.uuid==uuid){name=p.name;p.uid=eid;mode=p.javaGameMode;break;}if(!javaSkinRequests.contains(uuid)){java::Textures textures;textures.slim=java::DefaultSlim(uuid);QueueJavaSkin(uuid,textures);}}entities.AddPlayer(eid,eid,uuid,name,pos,pitch,yaw,yaw,0,java::ItemName(item,0));entities.SetJavaPlayerInfo(uuid,name,mode);entities.SetBoundingBox(eid,.6f,1.8f);ApplyJavaMetadata(eid,meta);return true;}
        case 0x0d:{auto item=in.Var(),collector=in.Var();if(in.ok)entities.Pickup(item,collector);return in.ok;}
        case 0x0e:{auto eid=in.Var();auto kind=in.U8();auto pos=EntityPosition(in);float pitch=Angle(in.U8()),yaw=Angle(in.U8());int32_t data=static_cast<int32_t>(in.U32());glm::dvec3 velocity{0};if(data>0)velocity=EntityVelocity(in);if(!in.ok)return false;auto type=ObjectType(kind);if(!type.empty()){
            int variant=kind==10?data:0;
            if(kind==70){const uint32_t packed=static_cast<uint32_t>(data);const auto raw=static_cast<uint16_t>(((packed&0xfff)<<4)|((packed>>12)&15));variant=BlockPalette::Instance().RuntimeId(JavaBlock(raw));}
            entities.AddEntity(eid,eid,type,pos,pitch,yaw,yaw,0,1,variant,0,0,true);
            if(kind==1)entities.SetBoundingBox(eid,1.5f,.6f);
            else if(kind==10)entities.SetBoundingBox(eid,.98f,.7f);
            else if(kind==78)entities.SetBoundingBox(eid,.5f,1.975f);
            if(data>0)entities.SetMotion(eid,velocity);
        }return true;}
        case 0x0f:{auto eid=in.Var();auto type=MobType(in.U8());auto pos=EntityPosition(in);float yaw=Angle(in.U8()),pitch=Angle(in.U8()),head=Angle(in.U8());auto velocity=EntityVelocity(in);std::vector<java::Metadata> meta;if(!java::ReadMetadata(in,meta))return false;if(!type.empty()){entities.AddEntity(eid,eid,type,pos,pitch,yaw,head,0,1,0,0,0,true);entities.SetMotion(eid,velocity);ApplyJavaMetadata(eid,meta);}return true;}
        case 0x10:{auto eid=in.Var();auto motive=in.String(128);int x,y,z;in.Position(x,y,z);auto direction=in.U8();if(in.ok){entities.AddEntity(eid,eid,"minecraft:painting",{x+.5,y+.5,z+.5},0,90.f*direction,90.f*direction,0,1,0,0,0);entities.SetPropertyText(eid,"painting_motive",motive);}return in.ok;}
        case 0x11:{auto eid=in.Var();auto pos=EntityPosition(in);auto count=in.U16();if(in.ok)entities.AddEntity(eid,eid,"minecraft:xp_orb",pos,0,0,0,0,1,count,0,0);return in.ok;}
        case 0x12:{auto eid=in.Var();double x=static_cast<int16_t>(in.U16())/8000.0,y=static_cast<int16_t>(in.U16())/8000.0,z=static_cast<int16_t>(in.U16())/8000.0;if(!in.ok)return false;if(eid==runtimeId){ServerMotion m;m.hasVelocity=true;m.velocity[0]=float(x);m.velocity[1]=float(y);m.velocity[2]=float(z);QueueServerMotion(m);}else entities.SetMotion(eid,{x,y,z});return true;}
        case 0x13:{auto count=in.Var();if(count>in.Remaining())return false;for(uint32_t i=0;i<count;i++){const auto eid=in.Var();if(eid==javaCameraEntity.load())javaCameraEntity=0;entities.RemoveRuntime(eid);}return in.ok;}
        case 0x14:{ // S14 base packet has no coordinates or rotation; do not reset the entity pose.
            in.Var();return in.ok&&in.Remaining()==0;}
        case 0x15:case 0x16:case 0x17:{auto eid=in.Var();double x=0,y=0,z=0;float yaw=0,pitch=0;bool move=id!=0x16,look=id!=0x15;if(move){x=static_cast<int8_t>(in.U8())/32.0;y=static_cast<int8_t>(in.U8())/32.0;z=static_cast<int8_t>(in.U8())/32.0;}if(look){yaw=Angle(in.U8());pitch=Angle(in.U8());}bool ground=in.U8()!=0;if(in.ok)entities.MoveJava(eid,{x,y,z},true,move,look?std::optional<float>(yaw):std::nullopt,look?std::optional<float>(pitch):std::nullopt,ground);return in.ok;}
        case 0x18:{auto eid=in.Var();double x=static_cast<int32_t>(in.U32())/32.0,y=static_cast<int32_t>(in.U32())/32.0,z=static_cast<int32_t>(in.U32())/32.0;float yaw=Angle(in.U8()),pitch=Angle(in.U8());bool ground=in.U8()!=0;if(in.ok)entities.MoveJava(eid,{x,y,z},false,true,yaw,pitch,ground);return in.ok;}
        case 0x19:{auto eid=in.Var();float head=Angle(in.U8());if(in.ok)entities.RotateJavaHead(eid,head);return in.ok;}
        case 0x1a:{auto eid=in.U32();auto action=in.U8();if(!in.ok)return false;if(action==2){if(eid==runtimeId)NoteHurt();else entities.Hurt(eid);}else if(action==3)entities.Die(eid);return true;}
        case 0x1b:{auto eid=static_cast<int32_t>(in.U32()),vehicle=static_cast<int32_t>(in.U32());bool leash=in.U8()!=0;if(in.ok&&!leash)entities.SetVehicle(eid,vehicle<0?0:vehicle);return in.ok;}
        case 0x1c:{auto eid=in.Var();std::vector<java::Metadata> meta;if(!java::ReadMetadata(in,meta))return false;ApplyJavaMetadata(eid,meta);return true;}
        case 0x1d:{auto eid=in.Var();auto effect=in.U8(),amp=in.U8();auto duration=in.Var();bool particles=in.U8()!=0;if(!in.ok||duration>2147483647u)return false;if(eid==runtimeId){std::lock_guard lock(statusMutex);std::erase_if(activeEffects,[&](const auto& e){return e.id==effect;});activeEffects.push_back({effect,amp,static_cast<int32_t>(duration),static_cast<uint64_t>(authTick),false,particles});}return true;}
        case 0x1e:{auto eid=in.Var();auto effect=in.U8();if(in.ok&&eid==runtimeId){std::lock_guard lock(statusMutex);std::erase_if(activeEffects,[&](const auto& e){return e.id==effect;});}return in.ok;}
        case 0x1f:{float progress=in.F32();auto level=in.Var();in.Var();if(!in.ok||!std::isfinite(progress))return false;std::lock_guard lock(statusMutex);vitals.level=static_cast<int>(level);vitals.xpProgress=progress;return true;}
        case 0x20:{auto eid=in.Var();auto count=in.U32();if(count>1024)return false;for(uint32_t i=0;i<count;i++){
            auto name=in.String(256);double base=in.F64();auto n=in.Var();if(!in.ok||!std::isfinite(base)||n>4096||n>in.Remaining()/25)return false;
            std::array<double,3> sum{};double mult=1;for(uint32_t j=0;j<n;j++){auto uuid=HexUuid(in.Raw(16));double amount=in.F64();auto op=in.U8();if(!in.ok||!std::isfinite(amount)||op>2)return false;
                if(eid==runtimeId&&name=="generic.movementSpeed"&&uuid=="662a6b8d-da3e-4c1c-8813-96ea6097278d")continue;
                if(op==2)mult*=1+amount;else sum[op]+=amount;}
            double value=java::AttributeValue(base,sum,mult);if(!std::isfinite(value))return false;
            if(eid==runtimeId&&name=="generic.movementSpeed"){std::lock_guard lock(attrMutex);ownAttributes["minecraft:movement"]=static_cast<float>(std::clamp(value,0.0,4.0));}
            else if(eid==runtimeId&&name=="generic.maxHealth"){std::lock_guard lock(statusMutex);vitals.maxHealth=static_cast<float>(std::clamp(value,1.0,1024.0));}
            else if(name=="generic.maxHealth")entities.SetAttribute(eid,"minecraft:health",0,static_cast<float>(std::clamp(value,1.0,1024.0)),static_cast<float>(std::clamp(value,1.0,1024.0)));
        }return in.ok;}
        case 0x21:{int x=static_cast<int32_t>(in.U32()),z=static_cast<int32_t>(in.U32());bool full=in.U8()!=0;uint16_t mask=in.U16();auto data=in.Array();if(!in.ok||!SaneColumn(x,z))return false;if(full&&mask==0&&(data.empty()||data.size()==256)){netLevel.RemoveChunk(x,z);blockEntities.RemoveChunk(x,z);RefreshJavaColumnBorder(x,z);return true;}if(data.size()!=java::ColumnBytes(mask,javaSkyLight,full))return false;java::Reader col{data};return JavaColumn(col,x,z,mask,javaSkyLight,full)&&col.Remaining()==0;}
        case 0x22:{int cx=static_cast<int32_t>(in.U32()),cz=static_cast<int32_t>(in.U32());uint32_t n=in.Var();if(!SaneColumn(cx,cz)||n>65536||n>in.Remaining()/3)return false;for(uint32_t i=0;i<n;i++){auto pos=in.U16();auto block=in.Var();if(!in.ok||block>65535)return false;SetJavaWorldBlock(cx*16+(pos>>12),(pos&255),cz*16+((pos>>8)&15),static_cast<uint16_t>(block));}return true;}
        case 0x23:{int x,y,z;in.Position(x,y,z);auto b=in.Var();if(!in.ok||b>65535)return false;SetJavaWorldBlock(x,y,z,static_cast<uint16_t>(b));return true;}
        case 0x24:{java::BlockAction action;if(!java::ReadBlockAction(in,action))return false;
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
        case 0x26:{bool sky=in.U8()!=0;uint32_t n=in.Var();if(n>512||n>in.Remaining()/10)return false;std::vector<java::ChunkColumn> cols(n);for(auto& c:cols){c.x=static_cast<int32_t>(in.U32());c.z=static_cast<int32_t>(in.U32());c.mask=in.U16();}size_t expected=0;for(auto& c:cols){if(!SaneColumn(c.x,c.z))return false;expected+=java::ColumnBytes(c.mask,sky,true);}if(!in.ok||in.Remaining()!=expected)return false;for(auto& c:cols)if(!JavaColumn(in,c.x,c.z,c.mask,sky,true))return false;return in.ok&&in.Remaining()==0;}
        case 0x27:{ // Explosion: server specifies destroyed cells and additive player knockback.
            float x=in.F32(),y=in.F32(),z=in.F32(),radius=in.F32();auto n=in.U32();
            if(!in.ok||!std::isfinite(x)||!std::isfinite(y)||!std::isfinite(z)||!std::isfinite(radius)||std::abs(x)>30000128||std::abs(y)>30000128||std::abs(z)>30000128||n>65536||in.Remaining()<12||n>(in.Remaining()-12)/3)return false;
            for(uint32_t i=0;i<n;i++){int dx=static_cast<int8_t>(in.U8()),dy=static_cast<int8_t>(in.U8()),dz=static_cast<int8_t>(in.U8());SetJavaWorldBlock(static_cast<int>(x)+dx,static_cast<int>(y)+dy,static_cast<int>(z)+dz,0);}
            ServerMotion motion;motion.hasVelocity=true;motion.javaAddVelocity=true;for(auto& v:motion.velocity){v=in.F32();if(!std::isfinite(v))return false;}if(in.ok)QueueServerMotion(motion);return in.ok;}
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
                case 2001:{auto runtime=BlockPalette::Instance().RuntimeId(JavaBlock(effect.BreakState()));ParticleEvent e;e.event=2001;e.x=effect.x;e.y=effect.y;e.z=effect.z;e.data=runtime;PushParticle(std::move(e));
                    SoundRequest r;r.kind=SoundRequest::Kind::Level;r.name="break";r.x=effect.x+.5f;r.y=effect.y+.5f;r.z=effect.z+.5f;r.extra=runtime;PushSound(std::move(r));break;}
                case 2002:sound("random.glass");particle(15,32,.3f);break;
                case 2003:particle(24,40,.5f);break;case 2004:particle(11,20,.4f);particle(26,20,.4f);break;
                case 2005:particle(21,15,.5f);break;
                default:break;
            }return true;}
        case 0x29:{
            java::NamedSound sound;if(!java::ReadNamedSound(in,sound))return false;
            SoundRequest r;r.name=std::move(sound.name);r.x=float(sound.x);r.y=float(sound.y);r.z=float(sound.z);
            r.volume=sound.volume;r.pitch=sound.pitch;r.serverInitiated=true;PushSound(std::move(r));return true;}
        case 0x2a:{java::ParticleBurst burst;if(!java::ReadParticleBurst(in,burst))return false;
            ParticleEvent event;if(burst.IsBlock())event.data=JavaBlock(burst.BlockState());event.javaBurst=burst;PushParticle(std::move(event));return true;}
        case 0x2b:{auto reason=in.U8();float value=in.F32();if(!in.ok||!std::isfinite(value))return false;
            if(reason==1)rainTarget=0;else if(reason==2)rainTarget=1;
            else if(reason==3&&value>=0&&value<=3&&std::floor(value)==value){gameType=value==3?6:static_cast<int>(value);ApplyGameTypeAbilities(gameType);if(value==3){mayFly=true;isFlying=true;noClip=true;}++abilitiesSeq;}
            else if(reason==7)rainTarget=std::clamp(value,0.f,1.f);else if(reason==8)thunderTarget=std::clamp(value,0.f,1.f);return true;}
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
        case 0x34:{java::MapPatch patch;if(!java::ReadMapPatch(in,patch))return false;
            std::lock_guard lock(worldExtraMutex);if(maps.size()>=256&&!maps.contains(patch.id))maps.erase(maps.begin());
            auto& m=maps[patch.id];m.javaScale=patch.scale;m.javaIcons=std::move(patch.icons);
            if(patch.width){if(m.pixels.empty())m.pixels.resize(16384);for(int yy=0;yy<patch.height;yy++)for(int xx=0;xx<patch.width;xx++){
                int x=patch.x+xx,y=patch.y+yy;m.pixels[y*128+x]=java::MapArgb(patch.pixels[yy*patch.width+xx],x,y);}}
            ++m.revision;return true;}
        case 0x35:{int x,y,z;in.Position(x,y,z);auto action=in.U8();json::Value nbt;
            if(!java::ReadJavaNbt(in,nbt)||in.Remaining()||y<0||y>255)return false;
            if(nbt.IsNull()){blockEntities.Remove(x,y,z);return true;}
            if(!nbt.Has("id")){static constexpr const char* ids[]={"","MobSpawner","Control","Beacon","Skull","FlowerPot","Banner"};if(action<7)nbt.Set("id",json::Value(ids[action]));}
            if(action==4){
                if(const auto* rotation=nbt.Find("Rot"))nbt.Set("Rotation",json::Value(double(static_cast<int>(rotation->NumberOr(0))&15)*22.5));
                static constexpr const char* names[]={"minecraft:skeleton_skull","minecraft:wither_skeleton_skull","minecraft:zombie_head","minecraft:player_head","minecraft:creeper_head"};
                const auto* kind=nbt.Find("SkullType");const int type=kind?static_cast<int>(kind->NumberOr(0)):0;
                if(auto raw=netLevel.GetJavaBlock(x,y,z);raw&&(*raw>>4)==144&&type>=0&&type<5){
                    auto& palette=BlockPalette::Instance();const int face=std::clamp(int(*raw&7),1,5);
                    if(auto hash=palette.FindHashMatching(names[type],{{"facing_direction",std::to_string(face)}}))netLevel.SetJavaAppearance(x,y,z,palette.Intern(hash));
                }
            }
            blockEntities.Set(x,y,z,nbt);return true;}
        case 0x36:{int x,y,z;in.Position(x,y,z);if(!in.ok||in.Remaining()||y<0||y>=256)return false;QueueSignEditor(x,y,z,true);return true;}
        case 0x37:{in.Raw(in.Remaining());return in.ok;}
        case 0x38:{auto action=in.Var(),count=in.Var();if(action>4||count>10000)return false;std::lock_guard lock(tabMutex);
            for(uint32_t i=0;i<count;i++){
                auto uuid=HexUuid(in.Raw(16));auto found=std::find_if(tabPlayers.begin(),tabPlayers.end(),[&](const auto& p){return p.uuid==uuid;});
                if(action==0){
                    auto name=in.String(64);auto n=in.Var();if(n>64)return false;
                    java::Textures textures; textures.slim=java::DefaultSlim(uuid);
                    for(uint32_t j=0;j<n;j++){auto property=in.String(64);auto value=in.String(65536);if(in.U8())in.String(16384);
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
        case 0x39:{uint8_t f=in.U8();float fly=in.F32(),walk=in.F32();if(!in.ok||!std::isfinite(fly)||!std::isfinite(walk)||fly<0||walk<0)return false;isFlying=(f&2)!=0;mayFly=(f&4)!=0;instabuild=(f&8)!=0;flySpeed=fly;walkSpeed=walk;++abilitiesSeq;return true;}
        case 0x3a:{std::vector<std::string> values;if(!java::ReadStringList(in,values))return false;
            std::lock_guard lock(worldExtraMutex);if(javaCompletionPending){javaCompletion=std::pair{std::move(*javaCompletionPending),std::move(values)};javaCompletionPending.reset();}return true;}
        case 0x3b:{auto name=in.String(64);auto mode=in.U8();std::string display;if(mode==0||mode==2){display=in.String();in.String(64);}else if(mode!=1)return false;if(!in.ok)return false;std::lock_guard lock(serverUiMutex);if(mode==1){objectives.erase(name);std::erase_if(scoreValues,[&](const auto& p){return p.first.objective==name;});if(sidebarObjective==name)sidebarObjective.clear();for(auto& slot:javaDisplayObjectives)if(slot==name)slot.clear();}else objectives[name]={name,display,1};scoreboardCache.Invalidate();return true;}
        case 0x3c:{auto name=in.String();auto action=in.Var();auto objective=in.String(64);int32_t score=0;if(action==0)score=static_cast<int32_t>(in.Var());else if(action!=1)return false;if(!in.ok)return false;std::lock_guard lock(serverUiMutex);auto [it,inserted]=javaScoreIds.try_emplace(name,static_cast<int64_t>(javaScoreIds.size()+1));if(action==0)scoreValues[{objective,it->second}]={name,score,0};else std::erase_if(scoreValues,[&](const auto& p){return p.first.id==it->second&&(objective.empty()||p.first.objective==objective);});scoreboardCache.Invalidate();return true;}
        case 0x3d:{auto slot=in.U8();auto name=in.String(64);if(!in.ok||slot>=javaDisplayObjectives.size())return false;std::lock_guard lock(serverUiMutex);javaDisplayObjectives[slot]=name;sidebarObjective=javaDisplayObjectives[1];scoreboardCache.Invalidate();return true;}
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
            auto data=in.Raw(in.Remaining());if(channel.starts_with("perlin:")){std::lock_guard lock(scriptMutex);scriptMessages.Push(channel,std::string_view(reinterpret_cast<const char*>(data.data()),data.size()));}
            // Unknown extension channels have no vanilla consumer and must not terminate the session.
            return in.ok;}
        case 0x43:{auto target=in.Var();if(!in.ok||in.Remaining())return false;javaCameraEntity=target==runtimeId?0:target;return true;}
        case 0x44:{std::lock_guard lock(worldExtraMutex);return javaBorder.Read(in,java::WorldBorder::Clock::now());}
        case 0x45:{auto action=in.Var();std::string text;int a=0,b=0,c=0;if(action<2)text=Chat(in.String());else if(action==2){a=static_cast<int32_t>(in.U32());b=static_cast<int32_t>(in.U32());c=static_cast<int32_t>(in.U32());}else if(action>4)return false;if(!in.ok)return false;std::lock_guard lock(statusMutex);auto now=TitleText::Clock::now();if(action==0)titleText.SetTitle(text,now);else if(action==1)titleText.SetSubtitle(text,now);else if(action==2)titleText.Durations(a,b,c,now);else if(action==3)titleText.Clear(now);else titleText.Reset(now);return true;}
        case 0x47:{auto header=Chat(in.String());auto footer=Chat(in.String());if(!in.ok||in.Remaining())return false;std::lock_guard lock(tabMutex);javaTabHeader=std::move(header);javaTabFooter=std::move(footer);return true;}
        case 0x48:{ // Explicitly decline server resource packs until a safe Java pack importer is available.
            in.String(32767*4);auto hash=in.String(128);if(!in.ok)return false;java::Writer reply;reply.String(hash);reply.Var(1);return SendJava(0x19,reply);}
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
