#pragma once
#include "client/systems/multiplayer/java/shared/PlayState.hpp"
#include "client/systems/multiplayer/bedrock/ChunkPipeline.hpp"
#include "client/systems/multiplayer/session/ServerUiState.hpp"
#include "client/systems/multiplayer/session/NetworkStats.hpp"
#include "client/systems/multiplayer/session/Views.hpp"
#include "util/ServerAddress.hpp"
#include "client/systems/multiplayer/java/Session.hpp"
#include "client/systems/multiplayer/bedrock/Session.hpp"
#include "network/java/JavaChat.hpp"
#include "network/java/JavaMovement.hpp"
#include "network/java/1.12.2/Java1122Wire.hpp"
#include "network/java/1.12.2/Java1122Combat.hpp"
#include "network/java/1.12.2/Java1122Chunks.hpp"
#include "network/java/1.12.2/Java1122Extras.hpp"
#include "network/java/JavaEntityMetadata.hpp"
#include "network/java/JavaInventory.hpp"
#include "network/java/JavaTeams.hpp"
#include "network/java/JavaTextures.hpp"
#include "network/java/JavaWorldEvents.hpp"
#include "network/java/JavaPlayState.hpp"
#include "client/systems/multiplayer/SessionPolicy.hpp"
#include "client/systems/multiplayer/TitleTextState.hpp"
#include "network/FriendWorld.hpp"
#include "client/systems/model/CommandInfo.hpp"
#include "world/level/Level.hpp"
#include "world/level/chunk/ChunkLoadOrder.hpp"
#include "network/bedrock/PacketDispatcher.hpp"
#include "protocol/Packets.hpp"
#include "client/systems/resources/SkinLoader.hpp"
#include "client/systems/model/EntityTracker.hpp"
#include "network/XboxAuth.hpp"
#include "network/Transport.hpp"
#include "network/bedrock/BatchPipeline.hpp"
#include "network/LatencySamples.hpp"
#include "util/ThreadPool.hpp"
#include "util/Platform.hpp"
#include "util/SnapshotCache.hpp"
#include "network/bedrock/PacketCipher.hpp"
#include "network/bedrock/PlayerConstants.hpp"
#include "client/systems/multiplayer/MoveInput.hpp"
#include "client/systems/multiplayer/MovementSpeedEffect.hpp"
#include "client/systems/multiplayer/InventorySlots.hpp"
#include "client/systems/multiplayer/InventoryTransactions.hpp"
#include "client/systems/multiplayer/InventorySnapshots.hpp"
#include "network/java/JavaWindows.hpp"
#include "client/systems/multiplayer/ItemCooldowns.hpp"
#include "client/systems/multiplayer/RecipeUnlocks.hpp"
#include "client/systems/multiplayer/GuiDataState.hpp"
#include "client/systems/multiplayer/DduiState.hpp"
#include "client/systems/multiplayer/BookDocument.hpp"
#include "client/systems/multiplayer/ModChannelQueue.hpp"

using EC_KEY = struct ec_key_st;
#include "client/systems/multiplayer/PackDownloader.hpp"

#include "client/systems/model/BlockEntities.hpp"
#include "client/systems/camera/CameraEffects.hpp"
#include <array>
#include <utility>
#include <condition_variable>
#include <deque>
#include <optional>
#include <atomic>
#include <future>
#include <iostream>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <queue>
#include <set>
#include <span>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

namespace perlin {

    struct SubChunkData;
    class ClientIdentity;
    class BlockPalette;

    class GameSession {
        BlockPalette& blockPalette;
        friend struct MovementProtocolTestAccess;
        friend struct ChunkPipelineTestAccess;

    public:
        enum class State {
            Disconnected,
            Connecting,
            WaitingNetworkSettings,
            WaitingPlayStatus,
            ResourcePacks,
            InGame,
            Failed,
        };

        using PacketHandler = std::function<void(uint32_t id, const std::vector<uint8_t>& body)>;

        GameSession();
        explicit GameSession(BlockPalette& palette);
        ~GameSession();

        GameSession(const GameSession&) = delete;
        GameSession& operator=(const GameSession&) = delete;

        const std::string& PlayerName() const;
        std::string WorldName() const;
        void SetPlayerName(const std::string& name);
        void SetNetherNetSignaling(SignalingRoute route);
        void FailConnect(std::string error);
        void SetInjectedTransport(std::unique_ptr<Transport> transport);
        void SetFriendLease(std::shared_ptr<friendworld::Lease> lease);
        void SetSkin(LoadedSkin loaded);
        const LoadedSkin& Skin() const;
        entity::EntityTracker& Entities();
        void SetAccount(std::shared_ptr<xbox::Account> a, std::string loginKey = {});
        void SetEmbeddedAccountCacheKey(std::string loginKey);
        static void PrewarmLogin(std::shared_ptr<xbox::Account> account, const std::string& loginKey);
        // Whether to join a server on an older Minecraft version, with a warning, or refuse it.
        void SetJoinOlderServers(bool on);
        void SetChunkRadius(int r);
        int RequestedRadius() const;
        void SetProtocolOverride(int protocol, std::string version);
        void RequestChunkRadiusNow();
        void SetNearRadius(int r);
        int NearRadius() const;
        void SetMaxViewDistance(int r);
        int GrantedRadius() const;

        bool Connect(const std::string& host, uint16_t port);
        void SelectJava189();
        void SelectJavaVersion(java::Version version);
        bool IsJava1122() const;
        bool IsJava() const;
        void SetJavaAuthorization(java::Connection::Authorize authorize);
        void SetJavaProfileTextures(java::Textures textures);
        bool SendJava(uint32_t id, const java::Writer& packet);
        bool SendJava1122(const java::v1122::Packet& packet);
        std::array<double, 3> JavaPosition() const;
        bool SendJavaMove(const movement::MoveInput& input);
        bool SendJavaAbilities(bool flying);
        bool SendJavaDig(uint32_t action, int x, int y, int z, int face);
        bool SendJavaPlace(int x, int y, int z, int face, const float click[3]);
        void PredictJavaBreak(int x, int y, int z);
        void PredictJavaPlace(int x, int y, int z, uint16_t state);
        // ItemStack.stackSize changes made by the client before the server's slot update.
        void JavaAdjustHeld(int delta, bool offhand = false);
        void SetJavaLocalAppearance(bool enabled);
        // Java 1.8.9 PlayerControllerMP packet operations. Each interaction first calls
        // JavaSyncHeldItem (syncCurrentPlayItem), as the reference controller does.
        void JavaTickStart();
        void JavaTickAttackCooldown();
        void JavaResetAttackCooldown();
        bool JavaSprintAttackBonus() const;
        float JavaAttackStrength(float partial = 0.0f) const;
        size_t JavaAttachedRocketCount() const;
        java::v1122::AdvancementState JavaAdvancements() const;
        bool JavaSelectAdvancementTab(const std::optional<std::string>& tab);
        bool JavaSetRecipeBookSettings(bool open, bool filter);
        bool JavaMarkRecipeShown(uint32_t recipe);
        bool JavaRequestRecipe(uint8_t window, uint32_t recipe, bool all);
        void JavaSyncHeldItem();
        bool SendJavaDigging(int action, int x, int y, int z, int face);
        bool SendJavaAttack(uint64_t target);
        bool SendJavaInteractAt(uint64_t target, float x, float y, float z, bool offhand = false);
        bool SendJavaInteract(uint64_t target, bool offhand = false);
        bool SendJavaBlockPlacement(int x, int y, int z, int face, float hitX, float hitY, float hitZ,
                                    bool offhand = false);
        bool SendJavaUseItem(bool offhand = false);
        bool SendJavaSwing(bool offhand = false);
        bool SendJavaReleaseItem();
        bool SendJavaHorseJump(int power);
        bool SendJavaStartElytra();
        bool SendJavaCreativeSlot(int slot, const java::Slot& item);
        java::Slot JavaHeldStack() const;
        bool JavaPickBlock(int x, int y, int z);
        bool JavaPickEntity(uint64_t target);
        bool JavaPickItem(int item, int damage);
        java::Slot JavaInventoryStack(int playerSlot) const;
        bool JavaInvulnerable() const;
        void JavaAdjustFlySpeed(float delta);
        // The local entity data watcher can independently change its sprint bit.
        int TakeJavaSprintState();
        float JavaMovementSpeed() const;
        void SetJavaSprintingAttribute(bool sprint);
        bool JavaRidingHorse() const;
        void SetJavaLookBlock(std::optional<std::array<int, 3>> block);
        // Last C03 rotation sent, unwrapped as EntityPlayerSP.rotationYaw.
        float JavaReportedYaw() const;
        void Disconnect();
        // Retirement is sticky: an abandoned session must never publish another world.
        void CancelConnect() noexcept;
        bool Cancelled() const noexcept;
        void Retire();
        void SetPackDirectory(const std::string& dir);
        std::vector<PackDownloader::PackFile> ServerPackFiles() const;
        bool Transferring() const;
        bool FlatWorld() const;
        // Changes with every StartGame, across sessions too: the local player starts over in a new world
        // instead of keeping the position it had in the last one.
        uint64_t WorldSerial() const;
        bool Hardcore() const;

        void Update();

        template <class P> bool Send(const P& packet) {
            const net::context::ScopedSettings codecScope(PacketCodecSettings());
            std::vector<uint8_t> body;
            if (!net::EncodeChecked(packet, body)) {
                std::cout << "[net] refusing to send malformed " << P::kName << std::endl;
                return false;
            }
            return Transmit(P::kId, body, true);
        }
        template <class P> bool SendUnreliable(const P& packet) {
            const net::context::ScopedSettings codecScope(PacketCodecSettings());
            std::vector<uint8_t> body;
            if (!net::EncodeChecked(packet, body)) {
                std::cout << "[net] refusing to send malformed " << P::kName << std::endl;
                return false;
            }
            return Transmit(P::kId, body, false);
        }

        template <class P, class Fn> void On(Fn&& fn) {
            dispatcher.On<P>(std::forward<Fn>(fn));
        }
        template <class P, class Fn> void OnPartial(Fn&& fn) {
            dispatcher.OnPartial<P>(std::forward<Fn>(fn));
        }

        using PlayerPose = session::PlayerPose;
        PlayerPose GetPose() const;
        uint64_t GetRuntimeId() const;
        bool SendPlayerAuthInput();
        bool SendPlayerAuthInputBlockAction(uint32_t action, int bx, int by, int bz, int face);
        void EndBlockActionTick();
        void EndItemUseOn();
        bool TakeBlockNamesLearned();
        bool ServerAuthoritativeBlockBreaking() const;
        std::string ServerBrand() const;
        static std::string BrandFrom(const std::string& engine, const std::string& gameVersion);

        using ServerForm = session::ServerForm;
        using BossBar = session::BossBar;
        using ScoreRow = session::ScoreRow;
        using ScoreboardView = session::ScoreboardView;
        using ServerToast = session::ServerToast;
        bool TakeServerForm(ServerForm& out);
        bool OpenHeldBook();
        bool TakeBook(book::Document& out);
        bool BookOpen(uint64_t token) const;
        void CancelBook(uint64_t token);
        bool FinishBook(const book::Document& document, bool sign);
        bool RunBookCommand(uint64_t token, size_t page, size_t action);

        bool TakeDduiScreen(ui::DduiScreen& out);
        bool ReadDduiScreen(const ui::DduiScreen& screen, json::Value& out, uint64_t& revision) const;
        bool DduiScreenIsOpen(uint32_t id) const;
        bool SendDduiUpdate(const ui::DduiScreen& screen, const std::string& path, const json::Value& value);
        bool CloseDduiScreen(uint32_t id, const std::string& reason);
        bool TakeFormClosed();
        bool SendFormResponse(uint32_t id, const std::string* data, bool busy);
        bool SendServerSettingsRequest();
        std::vector<BossBar> BossBars() const;
        std::shared_ptr<const ScoreboardView> ScoreboardSnapshot() const;
        ScoreboardView Scoreboard() const;
        bool TakeToast(ServerToast& out);
        bool TakePickItemNotice(GuiDataState::Notice& out);
        GuiDataState::Flash PickItemFlash() const;
        void TickServerGui();
        void ResetServerGui();
        using InventoryUiOptions = session::InventoryUiOptions;
        using FurnaceUiOptions = session::FurnaceUiOptions;
        InventoryUiOptions GetInventoryUiOptions() const;
        FurnaceUiOptions GetFurnaceUiOptions(int type) const;
        uint32_t InputLocks() const;
        bool IsImmobile() const;
        uint32_t HiddenHud() const;
        std::atomic<bool> serverAuthBreaking{true};
        mutable std::mutex brandMutex;
        std::string serverBrand;

        using BlockActionData = movement::BlockActionData;
        using MoveInput = movement::MoveInput;
        bool SendMoveInput(const MoveInput& input);

        using VehicleCorrection = session::VehicleCorrection;
        bool TakeVehicleCorrection(VehicleCorrection& out);
        std::optional<std::array<float, 3>> OwnSeatOffset() const;

        std::string OwnNameTag() const;
        bool RidingAsDriver() const;
        int JavaPassengerIndex() const;
        int JavaPassengerCount() const;
        void SetPredictedVehicle(uint64_t runtime);

        using ServerMotion = session::ServerMotion;
        uint64_t LastAuthTick() const;
        uint64_t CorrectionCount() const;
        using CommandResult = session::CommandResult;
        CommandResult LastCommandResult() const;
        bool TakeServerMotion(ServerMotion& out);
        float MovementSpeedAttribute() const;
        using EffectState = session::EffectState;
        float PredictedMovementSpeed(bool sprinting, std::optional<float> freezeStrength = std::nullopt,
                                     std::span<const EffectState> effects = {});
        using MovementAttributeState = session::MovementAttributeState;
        MovementAttributeState CaptureMovementAttribute() const;
        std::array<bool, 4> MovementAttributePresence() const;
        static void ApplyMovementAttribute(MovementAttributeState& state,
                                           const proto::PlayerAttributesEntry& entry);
        static float PredictedMovementSpeed(MovementAttributeState& state, bool sprinting,
                                            std::optional<float> freezeStrength = std::nullopt,
                                            std::span<const EffectState> effects = {});
        float PredictedMovementSpeed(bool sprinting, std::optional<float> freezeStrength,
                                     MovementAttributeState& snapshot,
                                     std::span<const EffectState> effects = {});
        static bool IsMovementAttribute(std::string_view name);
        using AttributeUpdate = session::AttributeUpdate;
        void ApplyAttributeUpdate(const AttributeUpdate& update);
        std::vector<AttributeUpdate> TakeAttributeUpdates();
        using FreezeUpdate = session::FreezeUpdate;
        std::vector<FreezeUpdate> TakeFreezeUpdates();
        std::optional<proto::PlayerAttributesEntry> MovementAttribute() const;
        bool ServerSprinting() const;
        bool ServerSwimming() const;
        std::array<float, 2> ActorSize() const;
        float OwnScale() const;
        float UnderwaterMovementSpeedAttribute() const;
        float LavaMovementSpeedAttribute() const;
        std::optional<float> AirDragAttribute() const;
        void ArmPredictionSync();
        bool SendPredictionSync();
        bool Initialized() const;
        void NoteBrokenSupport(int x, int y, int z, std::vector<std::pair<int, uint16_t>> above);
        void QueueInputFlag(uint32_t flag);
        void PruneChunks(int centerChunkX, int centerChunkZ, int radiusChunks);
        bool SendLoadingScreen(bool start, std::optional<uint32_t> id = std::nullopt);
        bool SendPlayerAuthInputWithFlags(const std::vector<uint32_t>& flags, float pitchOverride,
                                          float yawOverride, uint32_t action = UINT32_MAX, int bx = 0,
                                          int by = 0, int bz = 0, int face = 1);
        bool SendChat(const std::string& message);
        // Script messages (ScriptMessagePacket): the carrier of the Perlin mod channel. The server
        // sends "perlin:<channel>" ones to client mods; the rest are the scripting API's own.
        using ScriptMessage = ModChannelQueue::Message;
        bool SendScriptMessage(const std::string& id, const std::string& data);
        std::vector<ScriptMessage> TakeScriptMessages();
        std::mutex scriptMutex;
        ModChannelQueue scriptMessages; // received, not yet taken by the mod host
        float TransportPingMs() const;
        uint64_t PacketsSent() const;
        uint64_t BytesSent() const;
        uint64_t BytesReceived() const;
        std::vector<std::string> ItemNameList();
        uint64_t PacketsReceived() const;
        std::vector<java::RichChat> TakeChat();
        using SoundRequest = session::SoundRequest;
        std::vector<SoundRequest> TakeSounds();
        using ParticleEvent = session::ParticleEvent;
        std::vector<ParticleEvent> TakeParticles();
        using PendingPlace = session::PendingPlace;
        bool SendCommand(const std::string& command);
        bool SendSettingsCommand(const std::string& command);
        bool SendSkinUpdate();
        std::string lastSentSkinName;
        uint64_t lastLocalOrbMs = 0;
        float lastOrbX = 0.0f, lastOrbY = 0.0f, lastOrbZ = 0.0f;
        uint32_t CommandsVersion() const;
        std::vector<ui::CommandInfo> Commands() const;
        using TabPlayer = session::TabPlayer;
        std::vector<TabPlayer> PlayerList() const;
        std::pair<std::string, std::string> JavaTabDecoration() const;
        // RendererLivingEntity / RenderLiving / RenderArmorStand / Render.canRenderName of 1.8.9.
        std::optional<std::string> JavaNameTag(const entity::Entity& e, bool pointed, bool withinScoreRange,
                                               bool ridden) const;
        std::vector<TabPlayer> JavaTabPlayers() const;
        std::vector<std::string> PlayerNames() const;
        void ReloadChunks();
        bool SendLatencyReply(uint64_t timestamp);
        using BlockCrack = session::BlockCrack;
        std::vector<BlockCrack> Cracks();
        void ClearCrack(int x, int y, int z);
        bool SendPlayerAction(uint32_t action, int bx, int by, int bz, int face = 1);
        void RequestRespawn();
        bool DeathPending() const;
        void ClearDeath();
        std::string DeathCause() const;
        void SetPose(float x, float y, float z, float yaw, float pitch);
        bool HaveBlockPos() const;
        bool GetWorldTime(int64_t& outDay, int& outTicksOfDay) const;
        bool GetWorldTicks(double& outTicks) const;
        void SetDayCycle(bool running);
        void SetEmbeddedPaused(bool paused);
        bool IsEmbeddedPaused() const;
        using WorldSettings = session::WorldSettings;
        using AdventureSettings = session::AdventureSettings;
        static constexpr int kTotemScreenAnimation = 1000;
        using ScreenAnimation = session::ScreenAnimation;
        ScreenAnimation TakeScreenAnimation();
        bool TakeCreditsRequest();
        bool SendCreditsFinished();
        AdventureSettings Adventure() const;
        WorldSettings World() const;
        int OwnPermission() const;
        int DimensionId() const;
        void NoteModChunk(bool loaded, int x, int z) const;
        bool DimensionChanging() const;
        uint32_t HurtCount() const;
        using HurtSource = session::HurtSource;
        HurtSource LatestHurtSource() const;
        float RainTarget() const;
        float ThunderTarget() const;
        void NoteTime(int64_t totalOrTod);
        void NoteClock(int64_t time, bool paused);
        void GetBlockPos(int out[3]) const;
        bool GetSpawn(float out[3]) const;

        void SetPacketHandler(PacketHandler h);
        void SetDroppedPackets(std::vector<uint32_t> ids);
        std::vector<std::pair<uint32_t, uint32_t>> PacketCounts();
        bool SendRaw(uint32_t id, const std::vector<uint8_t>& body);
        void SetDroppedOutgoing(std::vector<uint32_t> ids);
        void InjectIncoming(uint32_t id, const std::vector<uint8_t>& body);
        uint64_t SpawnLocalActor(const std::string& owner, const entity::LocalActor& actor);
        bool UpdateLocalActor(const std::string& owner, uint64_t id, const entity::LocalActor& actor);
        bool RemoveLocalActor(const std::string& owner, uint64_t id);
        std::vector<std::pair<uint64_t, entity::LocalActor>> LocalActors(const std::string& owner) const;
        std::optional<entity::LocalActor> FindLocalActor(const std::string& owner, uint64_t id) const;
        void SweepLocalActors(const std::set<std::string>& running);
        void ClearLocalActors();
        using RecordTap = std::function<void(int dir, uint32_t id, const std::vector<uint8_t>& body)>;
        void SetRecordTap(RecordTap t);
        using SentTap = std::function<void(uint32_t id, const std::vector<uint8_t>& body)>;
        void SetSentTap(SentTap t);
        void BeginReplayMode(const std::string& name, uint64_t localRuntimeId, int protocol);
        void AdoptWorld(GameSession& old);
        void WaitChunkWorkIdle();
        void ReplayEpoch(int64_t epoch);
        bool ReplayCanRewind(int64_t epoch) const;
        bool ReplayRewindWorld(int64_t epoch);
        bool IsReplay() const;
        using ReplayClientEvent = session::ReplayClientEvent;
        void ReplaySelectSlot(int slot);
        void InjectClientPacket(uint32_t id, const std::vector<uint8_t>& body);
        void TakeReplayClientEvents(std::vector<ReplayClientEvent>& out);
        bool ChunkWorkIdle();
        std::string ServerAddress() const;
        std::string GameVersion() const;

        State GetState() const;
        PackDownloader::Progress PackProgress() const;
        std::string LastError() const;
        using DisconnectInfo = session::DisconnectInfo;
        DisconnectInfo GetDisconnectInfo() const;
        bool RequestReconnect();
        int ServerProtocol() const;
        bool MayFly() const;
        bool Instabuild() const;
        bool MayMine() const;
        bool TakeChargedItemUseReset();
        bool TakeServerStoppedUsingItem();
        bool IsFlying() const;
        uint32_t AbilitiesSeq() const;
        void ApplyGameTypeAbilities(int worldGameType);
        bool Invisible() const;
        bool Sleeping() const;
        bool SendStopSleeping();
        bool ServerGliding() const;
        bool PushTowardsClosestSpace() const;
        std::array<uint64_t, 2> OwnActorFlags() const;
        // Protocol 5 is "default", not Survival. Resolve it once here for all
        // UI, inventory, player physics and mod consumers of the local mode.
        int GameType() const;
        bool Spectator() const;
        bool NoClip() const;
        float FlySpeed() const;
        float VFlySpeed() const;
        float WalkSpeed() const;
        uint64_t CurrentServerTick() const;
        bool HaveStartPos() const;
        void GetStartPos(float out[3]) const;
        bool ColumnSettled(int cx, int cz) const;
        bool HaveWorldSpawn() const;
        void GetWorldSpawn(int out[3]) const;

        using ItemStackInfo = session::ItemStackInfo;
        using Vitals = session::Vitals;
        using InventoryView = session::InventoryView;
        using FurnaceProgress = session::FurnaceProgress;
        FurnaceProgress Furnace() const;
        static constexpr int kInvArmor0 = inventory::kArmor0, kInvOffhand = inventory::kOffhand,
                             kInvCraft0 = inventory::kCraft0, kInvOutput = inventory::kOutput,
                             kInvCursor = inventory::kCursor, kInvWork0 = inventory::kWork0,
                             kInvSlots = inventory::kPlayerSlots, kInvHorse0 = inventory::kHorse0,
                             kInvHorseCount = inventory::kHorseCount, kInvChest0 = inventory::kChest0,
                             kInvChestCount = inventory::kChestCount, kInvTotal = inventory::kTotal;
        static bool IsCraftAddr(int a);
        using CreativeGroup = session::CreativeGroup;
        using CreativeItem = session::CreativeItem;
        using CreativeCatalog = session::CreativeCatalog;
        CreativeCatalog Creative() const;
        uint32_t CreativeVersion() const;
        void InvCreativeTake(uint32_t entryId, int mode);
        void InvDestroyCursor();
        void InvClick(int addr, bool right);
        void InvShiftClick(int addr);
        void InvHotbarKey(int addr, int hotbar);
        void InvSwapOffhand(int addr);
        void SwapOffhand();
        std::atomic<bool> useOffhand{false};
        std::atomic<bool> previewOffhand{false};
        std::atomic<bool> attackOffhand{false};
        void InvDropCursor(bool whole);
        void InvDropSlot(int addr, bool whole);
        void InvReturnCursor();
        void InvPump();
        bool InvBusy() const;
        using TitleText = TitleTextState;
        Vitals GetVitals() const;

        using LocatorWaypoint = session::LocatorWaypoint;
        std::vector<LocatorWaypoint> GetLocatorWaypoints() const;
        std::map<int64_t, std::optional<glm::vec3>> GetTrackedPlayerLocations() const;
        InventoryView GetInventory() const;
        // Java 1.8.9 screens the client drives itself (JavaScreens.cpp).
        using JavaTradeView = session::JavaTradeView;
        using JavaScreenView = session::JavaScreenView;
        JavaScreenView GetJavaScreen() const;
        void JavaEnchant(int option);
        void JavaAnvilFocus(bool focused);
        void JavaAnvilEdited(const std::string& text);
        void JavaBeaconButton(int id);
        void JavaBeaconConfirm();
        void JavaBeaconCancel();
        void JavaTradeStep(int delta);
        std::vector<ItemStackInfo> JavaCreativeItems(int tab);
        ItemStackInfo JavaCreativeIcon(int tab);
        void JavaCreativeOpened();
        void JavaCreativeClick(int tab, int target, int index, int button, int clickType);
        void JavaCreativeDrag(int tab, const std::vector<int>& slots, int button);
        void JavaOpenCommandBlock(int x, int y, int z);
        void JavaOpenCommandMinecart(uint64_t eid);
        void JavaSpectatorMenu();
        bool TakeJavaPackApply(std::string& path);
        void JavaPackApplied();
        EquipmentSnapshot<ItemStackInfo> GetEquipment() const;
        std::array<ItemStackInfo, 4> GetArmor() const;
        ItemStackInfo GetArmorItem(unsigned slot) const;
        int64_t InventoryHorseEntity() const;
        int WaterWalkSpeedEnchant() const;
        int SoulSpeedEnchant() const;
        int SwiftSneakEnchant() const;
        TitleText GetTitleText() const;
        bool SelectHotbarSlot(int slot);
        bool SendSwingArm(const char* source = "build");

        bool PredictPlace(int x, int y, int z, int32_t heldRuntimeId);
        bool PredictBridgePlace(int x, int y, int z, int32_t heldRuntimeId, int face, const float click[3]);
        bool SendUseItemOnBlock(int bx, int by, int bz, int face, const float click[3], const float eye[3],
                                int use, const int dest[3], bool repeat = false);
        bool SendUseItemInAir(const float eye[3], bool held);
        void TickItemCooldowns();
        int32_t ItemCooldownTicks(std::string_view itemName) const;
        bool ItemUseOnCooldown(std::string_view itemName) const;
        bool HeldItemUseOnCooldown() const;
        bool HeldItemIsChargedCrossbow() const;
        // Item startup gates only. The caller supplies its water/rain state and
        // keeps attempted transactions independent from local use prediction.
        bool CanStartUsingHeldItem(bool inWaterOrRain) const;
        int HeldItemEnchantLevel(int id) const;
        void SetUseOffhand(bool v);
        bool UsingOffhand() const;
        void SetAttackOffhand(bool v);
        bool SendReleaseItem(const float eye[3]);
        bool SendAttackEntity(uint64_t targetRuntimeId, const float eye[3], const float click[3]);
        bool SendInteractEntity(uint64_t targetRuntimeId, const float eye[3], const float click[3]);
        bool SendLeaveVehicle();
        int64_t RidingUid() const;
        int64_t SelfUid() const;
        bool SendPickBlock(int bx, int by, int bz);
        bool SendPickEntity(uint64_t runtimeId);
        bool SendDropSelected(int count);
        bool OpenInventory();
        bool OpenMountInventory();
        bool CloseInventory();
        bool SwapInventorySlots(int a, int b);
        bool DropInventorySlot(int slot, bool whole);
        std::vector<EffectState> GetEffects() const;
        using EffectUpdate = session::EffectUpdate;
        std::vector<EffectUpdate> TakeEffectUpdates();
        using MotionUpdate = session::MotionUpdate;
        using ServerMovementEffect = session::ServerMovementEffect;
        std::vector<ServerMovementEffect> TakeMovementEffects();
        bool WorkbenchOpen() const;
        bool TakeWorkbenchOpened();
        bool TakeHorseOpened();
        bool TakeChestOpened();
        bool ChestOpen() const;
        bool HorseOpen() const;
        using RecipeEntry = session::RecipeEntry;
        std::vector<RecipeEntry> GetRecipes(int side) const;
        void InvFillRecipe(int index);
        void InvSpread(const std::vector<int>& slots, int mode);
        void InvCreativeClone(int addr);
        void InvCreativePlace(int addr);
        uint32_t CreativeEntryFor(const ItemStackInfo& info) const;
        bool InventoryIsOpen() const;
        bool TakeServerClosedInventory();

        using SignEditRequest = session::SignEditRequest;
        using MapView = session::MapView;
        using NpcDialogueView = session::NpcDialogueView;
        using TradeView = session::TradeView;
        CameraEffects& Camera();
        bool TakeSignRequest(SignEditRequest& out);
        bool SendSignText(int x, int y, int z, bool front, const std::string& text);
        int WindowProperty(int window, int property, int fallback) const;
        bool TakeNpcDialogue(NpcDialogueView& out);
        bool TakeTrade(TradeView& out);
        std::optional<MapView> Map(int64_t id) const;
        java::BorderBounds JavaBorder() const;
        std::map<std::string, int32_t> JavaStatistics() const;
        std::string JavaServerBrand() const;
        uint64_t JavaCameraEntity() const;
        bool RequestJavaCompletion(const std::string& text);
        std::optional<std::pair<std::string, std::vector<std::string>>> TakeJavaCompletion();
        bool RequestJavaStatistics();
        Level& NetLevel();
        BlockEntityStore& BlockEntities();
        const BlockEntityStore& BlockEntities() const;
        bool HasSpawn() const;
        int ChunksReceived() const;
        void PumpRequests(int budget);
        int PendingSubChunkRequests() const;

        static const char* PacketName(uint32_t id);

    private:
        bool SendJavaUse(const std::optional<java::session::BlockHit>& hit, bool offhand);
        using ChunkLoadContext = bedrock::ChunkPipeline::ChunkLoadContext;
        bool BedrockSendUseItemOnBlock(int bx, int by, int bz, int face, const float click[3],
                                       const float eye[3], int use, const int dest[3], bool repeat);
        bool JavaSendUseItemInAir(const float eye[3], bool held);
        bool BedrockSendUseItemInAir(const float eye[3], bool held);
        bool BedrockSendReleaseItem(const float eye[3]);
        bool BedrockSendAttackEntity(uint64_t targetRuntimeId, const float eye[3], const float click[3]);
        bool JavaSendInteractEntity(uint64_t targetRuntimeId, const float eye[3], const float click[3]);
        bool BedrockSendInteractEntity(uint64_t targetRuntimeId, const float eye[3], const float click[3]);
        bool BedrockSendLeaveVehicle();
        bool BedrockSendPickBlock(int bx, int by, int bz);
        bool JavaSendCreditsFinished();
        bool BedrockSendCreditsFinished();
        bool BedrockSendPickEntity(uint64_t runtimeId);
        bool JavaSendDropSelected(int count);
        bool BedrockSendDropSelected(int count);
        bool BedrockOpenInventory();
        bool JavaOpenMountInventory();
        bool BedrockOpenMountInventory();
        bool BedrockCloseInventory();
        bool JavaTakeServerClosedInventory();
        bool BedrockTakeServerClosedInventory();
        bool JavaInvBusy() const;
        bool BedrockInvBusy() const;
        void BedrockInvPump();
        void BedrockInvFillRecipe(int index);
        void JavaInvCreativeClone(int addr);
        void BedrockInvCreativeClone(int addr);
        void BedrockInvCreativePlace(int addr);
        void BedrockInvCreativeTake(uint32_t entryId, int mode);
        void BedrockInvDestroyCursor();
        void BedrockInvDropCursor(bool whole);
        bool BedrockSendDropRequest(int slot, int count);
        bool JavaSwapInventorySlots(int a, int b);
        bool BedrockSwapInventorySlots(int a, int b);
        void BedrockInvDropSlot(int addr, bool whole);
        void BedrockInvReturnCursor();
        FurnaceProgress JavaFurnace() const;
        FurnaceProgress BedrockFurnace() const;
        void JavaInvClick(int addr, bool right);
        void BedrockInvClick(int addr, bool right);
        void BedrockInvShiftClick(int addr);
        void JavaInvHotbarKey(int addr, int hotbar);
        void BedrockInvHotbarKey(int addr, int hotbar);
        void BedrockInvSwapOffhand(int addr);
        void JavaSwapOffhand();
        void BedrockSwapOffhand();
        void JavaInvSpread(const std::vector<int>& slots, int mode);
        void BedrockInvSpread(const std::vector<int>& slots, int mode);
        struct InventoryMover;
        void StackAddress(proto::StackRequestSlotInfo& slot, int address, const proto::ItemV4& raw);
        static uint64_t ReceivedChunkGeneration(const Level& level);
        bool CanUpdate() const;
        void ResetJavaConnection();
        bool PredictPlaceState(int x, int y, int z, int32_t runtimeId, bool resolved);
        void HandleBatch(PreparedBatch batch);
        bool NextBatch(PreparedBatch& batch);
        void StartBatchPipeline();
        void StopBatchPipeline();
        void OnGamePacket(uint32_t id, const std::vector<uint8_t>& body, bool injected = false);
        void RegisterPacketHandlers();
        void RegisterSessionHandlers();
        void RegisterWorldStateHandlers();
        void RegisterLevelHandlers();
        void RegisterLocalPlayerHandlers();
        void RegisterEntityLifecycleHandlers();
        void RegisterEntityStateHandlers();
        void RegisterPlayerRuleHandlers();
        void ParseBlockEntities(const uint8_t* data, size_t size, bool scan,
                                const ChunkLoadContext* context = nullptr);
        BlockEntityStore blockEntities;
        void RegisterServerUiHandlers();
        void RegisterWorldExtraHandlers();
        void RegisterProtocolExtras();
        void RegisterIgnoredHandlers();
        struct PropertyDef {
            std::string name;
            int type = 0;
            std::vector<std::string> values;
        };
        void ParsePropertySchema(const std::vector<uint8_t>& nbt);
        void ApplyEntityProperties(uint64_t rid, const std::string& type,
                                   const proto::EntityProperties& props);
        mutable std::mutex propertyMutex;
        std::unordered_map<std::string, std::vector<PropertyDef>> propertySchemas;
        CameraEffects cameraEffects;
        mutable std::mutex worldExtraMutex;

        using OpenBookState = session::ServerUiState::OpenBookState;
        using Objective = session::ServerUiState::Objective;
        using ScoreKey = session::ServerUiState::ScoreKey;
        using ScoreValue = session::ServerUiState::ScoreValue;
        session::ServerUiState serverUi;

        std::atomic<uint32_t> inputLocks{0};
        std::atomic<bool> immobile{false};
        std::atomic<bool> legacyInventory{false};
        std::vector<proto::ItemV4> legacyDrops;
        std::atomic<uint32_t> hiddenHud{0};
        net::PacketDispatcher dispatcher;
        bool SendRequestNetworkSettings();
        bool SendLogin();
        bool SendResourcePackResponse(proto::ResourcePackClientResponsePacketResponseStatus status);
        bool SendRequestChunkRadius();
        bool SendClientCacheStatus();
        bool SendSetLocalPlayerAsInitialized();
        void ResetMovementProtocolState();
        void QueueTeleportAcknowledgment();
        void FinishLoadingIfReady();

        bool Transmit(uint32_t packetId, const std::vector<uint8_t>& body, bool reliable);

        using DeferredChunkChanges = bedrock::ChunkPipeline::DeferredChunkChanges;
        using PreparedSubChunk = bedrock::ChunkPipeline::PreparedSubChunk;
        using ChunkPacket = bedrock::ChunkPipeline::ChunkPacket;
        using NearestQueue = bedrock::ChunkPipeline::NearestQueue;
        using ColumnInfo = bedrock::ChunkPipeline::ColumnInfo;
        using BlobWait = bedrock::ChunkPipeline::BlobWait;
        using SubChunkBody = bedrock::ChunkPipeline::SubChunkBody;
        bedrock::ChunkPipeline chunkPipeline;

        void HandleLevelChunk(const proto::LevelChunkPacket& packet,
                              std::optional<ChunkLoadContext> resumed = std::nullopt);
        void HandleSubChunk(const proto::SubchunkPacket& packet);
        void QueueSubChunkRequests(int dim, int cx, int cz, int firstSubY, int count, bool distant = false);
        void UpdateColumnLod();
        void FillUnstreamedColumns();
        bool clientGen = false;
        bool flatWorld = false;
        std::atomic<uint64_t> worldSerial{0};
        bool hardcore = false;
        int maxViewDistance = 32;
        std::atomic<int> grantedRadius{0};
        std::atomic<int64_t> lastColumnMs{0};
        std::chrono::steady_clock::time_point lastFill;
        uint64_t statFilled = 0;
        bool PrepareSubChunk(int cx, int cz, int absSubY, const SubChunkData& sc, PreparedSubChunk& prepared);
        bool ChunkContextCurrent(const ChunkLoadContext& context, bool requireSlot) const;
        bool ChunkInputCurrent() const;
        void RecordChunkCellUpdate(int x, int y, int z, unsigned layer, uint16_t value);
        void RecordChunkBlockEntityUpdate(int x, int y, int z);
        std::shared_ptr<DeferredChunkChanges> ActiveChunkChanges(int x, int y, int z);
        void ApplyPendingChunkChanges(const ChunkLoadContext& context, PreparedSubChunk& prepared) const;
        bool HasNewerChunkBlockEntity(const ChunkLoadContext& context, int x, int y, int z) const;
        void ApplyBiomeColumn(int cx, int cz, const std::vector<uint8_t>& payload);

        void ChunkWorkerMain();
        void StartChunkWorker();
        void StopChunkWorker();
        enum class ChunkBarrierResult { Ready, Cancelled, Reentrant };
        ChunkBarrierResult WaitForEarlierChunkWork(uint64_t generation);
        void CancelQueuedChunkWork();
        bool ChunkReceiveBackpressured();
        void QueueChunkPacket(uint32_t id, const std::vector<uint8_t>& body,
                              const net::context::Settings& codec);
        bool ConnectWithRetry(const std::string& host, uint16_t port, bool transfer);
        bool ConnectImpl(const std::string& host, uint16_t port, const nethernet::JoinPreference& preference);
        bool FinishAuthentication();
        session::OutdatedSide loginRejection = session::OutdatedSide::None;
        void BeginTransfer();
        void ResetForTransfer();
        PackDownloader packs;
        std::future<std::pair<bool, std::string>> authTask;
        size_t packsExpected = 0;
        std::atomic<bool> cancelled{false};
        std::atomic<bool> transferring{false};
        std::atomic<bool> transferRequested{false};
        std::thread transferThread;
        bool IsTransferWorker() const;
        void UpdateBedrock();
        std::mutex updateMutex;
        std::string transferHost;
        uint16_t transferPort = 0;
        std::string lastHost;
        uint16_t lastPort = 0;
        mutable std::mutex disconnectMutex;
        DisconnectInfo disconnectInfo;
        void SetDisconnectInfo(int reason, const std::string& message, bool lost);
        void SetOutdated(int who);

        bedrock::Session bedrockSession;
        std::unique_ptr<java::session::Session> javaSession;
        java::Connection* JavaTransport() const;

        using JavaLocalForm = java::PlayState::JavaLocalForm;
        using JavaPackJob = java::PlayState::JavaPackJob;
        using JavaClickRequest = java::PlayState::JavaClickRequest;
        using JavaSkinRequest = java::PlayState::JavaSkinRequest;
        using JavaSkinJob = java::PlayState::JavaSkinJob;
        java::PlayState javaPlay;

        void JavaWindowOpenedLocked();
        void JavaWindowChangedLocked(bool serverResult = false);
        void SendJavaAnvilNameLocked();
        std::string JavaDisplayName(const java::Slot& s) const;
        std::string JavaItemViewName(const java::Slot& s) const;
        bool JavaCustomPayload(const std::string& channel, java::Reader& in);
        const std::vector<java::Slot>& JavaCreativeStacks(int tab);
        java::Slot JavaCatalogSlot(int index);
        void JavaCreativeSyncLocked();
        bool SendJavaCreativeSlotRaw(int slot, const java::Slot& item);
        void JavaCreativeDropLocked(const java::Slot& stack);
        uint32_t PushJavaFormLocked(JavaLocalForm form, const std::string& json);
        void JavaShowCommandBlock(java::CommandBlockEdit edit);
        void JavaSpectatorPlayers(const std::vector<std::string>& names);
        void JavaSpectatorTeams();
        void JavaResourcePack(const std::string& url, const std::string& hash);
        void JavaDownloadPack(const std::string& url, const std::string& hash);
        bool JavaLocalFormResponse(uint32_t id, const std::string* data);
        ItemStackInfo JavaItemView(const java::Slot& item);
        void SyncJavaInventoryLocked();
        bool JavaClick(int addr, int button, int mode);
        bool JavaClickLocked(int slot, int button, int mode);
        int JavaWireSlotLocked(int addr) const;
        void ResetJavaWindowLocked();
        bool OpenJavaInventory();
        bool CloseJavaInventory();
        void JavaInventoryPump();
        bool JavaWindowPacket(uint32_t id, java::Reader& in);
        void ResetJavaPlayExtras(bool newConnection);
        void SetJavaSleeping(uint64_t id, bool asleep);
        void JavaSendClientSettings();
        void JavaApplyGameType(int type);
        bool ConnectJava(const std::string& host, uint16_t port);
        void UpdateJava();
        void ApplyJavaMetadata(uint64_t eid, const std::vector<java::Metadata>& metadata);
        void QueueJavaSkin(const std::string& uuid, const java::Textures& textures);
        void PublishJavaSkin(const std::string& uuid, const std::shared_ptr<const entity::SkinData>& skin);
        void PumpJavaSkins();
        bool HandleJavaPacket(uint32_t id, java::Reader& packet);
        bool DecodeJavaPacket(uint32_t id, java::Reader& packet);
        bool DecodeJavaPlayerPacket(uint32_t id, java::Reader& in);
        bool DecodeJavaEntitiesPacket(uint32_t id, java::Reader& in);
        bool DecodeJavaWorldPacket(uint32_t id, java::Reader& in);
        bool DecodeJavaInterfacePacket(uint32_t id, java::Reader& in);
        bool DecodeJava1122Packet(uint32_t id, java::Reader& packet);
        bool JavaColumn(java::Reader& in, int x, int z, uint16_t mask, bool sky, bool full,
                        const java::v1122::Column* modern = nullptr);
        bool JavaColumn1122(java::Reader& in);
        bool ReadJavaEntityMetadata(java::Reader& in, uint64_t eid, std::string_view type, bool player,
                                    bool living, std::vector<java::Metadata>& out);
        uint16_t JavaBlock(uint16_t state);
        void RefreshJavaAppearance(int x, int y, int z, JavaBlockSnapshotReader& reader);
        void RefreshJavaColumnBorder(int x, int z);
        void SetJavaWorldBlock(int x, int y, int z, uint16_t state);
        void QueueSignEditor(int x, int y, int z, bool front);
        LatencySamples receiveLatency, codecLatency, dispatchLatency, transmitLatency;
        std::atomic<float> transportPingMs{-1.0f};
        std::chrono::steady_clock::time_point nextTransportSample{};
        SignalingRoute signalingRoute;
        std::unique_ptr<ClientIdentity> identity;
        std::atomic<State> state{State::Disconnected};
        std::string lastError;
        PacketHandler onPacket;
        RecordTap recordTap;
        SentTap sentTap;
        std::atomic<bool> sentTapActive{false};
        std::mutex tapMutex;
        std::atomic<bool> tapActive{false};
        bool replayMode = false;
        net::PacketDispatcher replayClientDispatcher;
        bool replayClientReady = false;
        std::vector<ReplayClientEvent> replayClientEvents;
        std::mutex dropMutex;
        std::vector<uint32_t> dropped;
        std::atomic<bool> dropActive{false};
        std::vector<uint32_t> droppedOut;
        std::atomic<bool> dropOutActive{false};

        Level netLevel;
        std::atomic<bool> blockNamesLearned{false};
        std::atomic<bool> itemUseOnActive{false};
        int itemUseDest[3] = {0, 0, 0};
        std::atomic<bool> haveLoggedInteraction{false};
        mutable std::mutex placeMutex;
        PendingPlace pendingPlace;
        void ConfirmPlace(int x, int y, int z, int32_t runtimeId);
        struct PredictedPlace {
            int x = 0, y = 0, z = 0;
            uint16_t id = 0, previous = 0;
            std::chrono::steady_clock::time_point at;
            uint64_t generation = 0;
        };
        std::mutex predictMutex;
        std::vector<PredictedPlace> predictedPlaces;
        void ExpirePredictions();
        void NoteUnknownBlock(int32_t networkId);
        std::atomic<bool> gotSpawn{false};
        std::atomic<int> chunksReceived{0};
        std::mutex reqMutex;
        mutable std::mutex tabMutex;
        mutable std::mutex deathMutex;
        std::string deathCause;
        bool deathPending = false;
        std::vector<TabPlayer> tabPlayers;
        std::string javaTabHeader, javaTabFooter;
        std::map<int64_t, int> permByUid;
        mutable std::mutex worldMutex;
        WorldSettings world;
        AdventureSettings adventure;
        ScreenAnimation screenAnimation;
        std::atomic<bool> creditsRequested{false};
        mutable std::mutex commandMutex;
        std::vector<ui::CommandInfo> commands;
        uint32_t commandVersion = 0;
        struct CrackState {
            int x = 0, y = 0, z = 0;
            double progress = 0.0;
            double perSecond = 0.0;
            std::chrono::steady_clock::time_point since;
            std::optional<uint32_t> javaBreaker;
            int javaStage = 0;
        };
        std::mutex crackMutex;
        std::vector<CrackState> crackStates;
        int lastClearedCrack[3] = {0, 0, 0};
        std::chrono::steady_clock::time_point lastClearedAt;
        void ForgetColumnRequestsIf(const std::function<bool(const ChunkPos&)>& discard,
                                    bool forgetLoadOrder = true);
        void CompleteRequest(const std::tuple<int, int, int, int>& key, bool retry);
        void DropSlot(const std::tuple<int, int, int, int>& key, std::vector<std::pair<int, int>>& completed);
        void FinishColumns(const std::vector<std::pair<int, int>>& columns);
        bool LoadBlobs(BlobWait& wait, std::vector<uint64_t>& missing, std::vector<uint64_t>& have);
        void SendBlobStatus(const std::vector<uint64_t>& missing, const std::vector<uint64_t>& have);
        void HandleCachedColumn(const proto::LevelChunkPacket& packet, const ChunkLoadContext& context);
        void HandleCacheMiss(const proto::ClientCacheMissResponsePacket& packet);
        std::vector<uint8_t> JoinBlobs(BlobWait& wait);
        void DecodeSubChunkBodies(const std::vector<SubChunkBody>& bodies);
        void RetryBlobWaits();

        std::string playerName = "Perlin";
        mutable std::mutex worldNameMutex;
        std::string worldName;
        LoadedSkin skin;
        entity::EntityTracker entities;
        mutable std::mutex localActorMutex;
        struct OwnedLocalActor {
            std::string owner;
            entity::LocalActor actor;
        };
        std::map<uint64_t, OwnedLocalActor> localActors;
        void RecordLocalActor(uint64_t id, bool removed, const entity::LocalActor& actor = {});
        std::shared_ptr<xbox::Account> account;
        std::shared_ptr<friendworld::Lease> friendLease;
        xbox::Credentials onlineCreds;
        std::string accountKey;
        std::shared_ptr<EC_KEY> swapKey;
        std::string playerUuid;
        std::string serverAddress;
        std::string gameVersion;
        int protocolOverride = 0;
        std::atomic<bool> joinOlderServers{true};
        std::string versionOverride;
        PlayerPose pose;
        uint64_t runtimeId = 0;
        int64_t uniqueId = 0;
        uint64_t authTick = 0;
        uint64_t serverTick = 0;
        float lastAuthPos[3] = {0, 0, 0};
        float lastAuthHead[3] = {0, 0, 0};
        bool haveLastAuthPos = false;
        proto::Vec3F HeadPos(const float fallback[3]) const;
        bool pendingTeleportAck = false;
        uint64_t pendingTeleportSerial = 0;
        uint64_t movementInputEpoch = 0;
        std::vector<uint32_t> pendingInputFlags;
        std::mutex pendingInputMutex;
        struct BrokenSupport {
            int x, y, z;
            std::vector<std::pair<int, uint16_t>> above;
            std::chrono::steady_clock::time_point at;
        };
        std::vector<BrokenSupport> brokenSupports;
        std::mutex supportMutex;
        std::chrono::steady_clock::time_point lastSwingAt;
        std::deque<BlockActionData> pendingBlockActions;
        uint32_t blockActionGroup = 0;
        std::deque<ServerMotion> serverMotions;
        void QueueServerMotion(ServerMotion motion);
        mutable std::mutex attrMutex;
        std::map<std::string, float> ownAttributes;
        std::array<uint64_t, 2> ownFlagWords{};
        std::array<bool, 2> ownFlagWordsKnown{};
        std::optional<proto::PlayerAttributesEntry> movementAttribute;
        MovementAttributeState movementState;
        std::vector<AttributeUpdate> pendingAttributeUpdates;
        std::vector<FreezeUpdate> freezeUpdates;
        void ApplyMovementAttribute(const proto::PlayerAttributesEntry& entry);
        int64_t ownPlayerFlags = 0;
        float ownScale = 1.0f, ownWidth = 0.6f, ownHeight = 1.8f;
        int predictionSyncCountdown = -1;
        bool flying = false;
        std::atomic<bool> initializedSent{false};
        bool startGameSeen = false;
        bool spawnSeen = false;
        bool repeatSpawn = false;
        bool spawnPoseConfirmed = false;
        bool spawnPlacementNeedsPose = false;
        std::atomic<bool> spawnPlacementPending{false};
        std::chrono::steady_clock::time_point spawnAt;
        std::chrono::steady_clock::time_point startGameAt;
        std::atomic<int> viewCenterChunk[2] = {0, 0};
        int viewRadiusChunks = 0;
        uint64_t movePacketsSent = 0;
        std::atomic<uint64_t> correctionsReceived{0};
        mutable std::mutex commandResultMutex;
        CommandResult commandResult;
        uint64_t statLevelChunks = 0, statRequestsSent = 0, statSubChunkReplies = 0, statSubChunksFailed = 0;
        std::atomic<uint64_t> statSubChunksApplied{0};
        std::chrono::steady_clock::time_point lastStatLog;
        float startPos[3] = {0, 0, 0};
        bool haveStartPos = false;
        SeenChunkColumns seenColumns;
        uint64_t statResult[8] = {};
        void LogChunkStats();
        int lastBlockPos[3] = {0, 0, 0};
        bool haveBlockPos = false;
        int chunkRadius = 8;
        std::atomic<int> serverProtocol{0};
        std::atomic<int32_t> shieldItemId{-1};
        net::context::Settings PacketCodecSettings() const;

        bool mayFly = false;
        bool noClip = false;
        bool instabuild = false;
        bool mayMine = true;
        std::atomic<bool> chargedItemUseReset{false};
        std::atomic<bool> serverUsingItem{false};
        std::atomic<bool> serverStoppedUsingItem{false};
        std::atomic<int> gameType{0};
        bool isFlying = false;
        uint32_t abilitiesSeq = 0;
        float flySpeed = 0.05f;
        float vFlySpeed = 1.0f;
        float walkSpeed = 0.1f;

        int worldSpawn[3] = {0, 0, 0};
        bool haveWorldSpawn = false;

        mutable std::mutex timeMutex;
        int64_t timeTotal = -1;
        bool clockPaused = false;
        std::atomic<bool> embeddedPaused{false}; // changes serialized by timeMutex
        uint64_t overworldClockId = 0x63d7ede73c38f916ULL;
        std::atomic<int> dimensionId{0};
        std::atomic<uint32_t> hurtCounter{0};
        float lastHealth = -1.0f;
        std::chrono::steady_clock::time_point lastHurtAt;
        void NoteHurt();
        void NoteKnockback(float vx, float vz);
        mutable std::mutex hurtMutex;
        HurtSource hurtSource;
        float knockX = 0, knockZ = 0;
        std::chrono::steady_clock::time_point knockAt;
        std::atomic<bool> dimAckPending{false};
        std::chrono::steady_clock::time_point dimAckSince;
        std::optional<uint32_t> dimLoadingId;
        void ResetWorldForDimension();
        void DropFormsForWorldChange();
        void FinishDimensionChange();
        std::atomic<float> rainTarget{0.0f};
        std::atomic<float> thunderTarget{0.0f};
        std::atomic<bool> dayCycleRunning{true};

        session::NetworkStats networkStats;

        std::chrono::steady_clock::time_point timeAt;

        void RegisterPlayerStateHandlers();
        void RegisterInventoryHandlers();
        void RegisterContainerHandlers();
        void RegisterEquipmentHandlers();
        void RegisterHudHandlers();
        ItemStackInfo ConvertItemStack(const proto::ItemV4& raw);
        void StoreInventoryItems(proto::WindowIDVarint window,
                                 const std::optional<proto::FullContainerName>& container, int firstSlot,
                                 const std::vector<proto::ItemV4>& items, bool whole);
        void ResetPlayerState();
        void ResetPlayerAbilities();
        void ResetPlayerAttributes();
        mutable std::mutex statusMutex;
        mutable std::mutex locatorMutex;
        std::vector<LocatorWaypoint> locatorWaypoints;
        std::map<int64_t, std::optional<glm::vec3>> trackedPlayerLocations;
        Vitals vitals;
        InventoryView inventory;
        proto::ItemV4 inventoryRaw[36];
        std::atomic<int64_t> ridingUid{0};
        std::atomic<int> javaPassengerIndex{0}, javaPassengerCount{0};
        std::atomic<bool> ridingDriver{false};
        std::atomic<uint64_t> predictedVehicleRuntime{0};
        std::optional<std::array<float, 3>> ownSeatOffset;
        std::string ownNameTag;
        std::mutex vehicleCorrectionMutex;
        std::deque<VehicleCorrection> vehicleCorrections;
        proto::ItemV4 extraRaw[20];
        proto::ItemV4 horseRaw[17];
        int horseWindow = -1;
        proto::ItemV4 chestRaw[54];
        // Contents a server sent for a container window before (or between) its ContainerOpen.
        // Some servers send InventoryContent first; the open would otherwise wipe it.
        struct PendingWindow {
            std::map<int, proto::ItemV4> slots;
            int size = 0;
            std::chrono::steady_clock::time_point at;
        };
        std::map<int, PendingWindow> pendingWindows;
        int chestWindow = -1;
        bool chestJustOpened = false;
        proto::ContainerSlotType chestSlotType = proto::ContainerSlotType::Container;
        // Session of the open 26.70 virtual container (VirtualContainerOpen), closed with
        // VirtualContainerClose instead of ContainerClose; set when the server asked to close it.
        std::optional<uint64_t> virtualContainerSession;
        bool virtualCloseRequested = false;
        std::chrono::steady_clock::time_point invServerAt[36]{};
        struct RecipeIngredientInfo {
            bool empty = true;
            std::string name, tag;
            int meta = 0;
        };
        struct RecipeInfo {
            bool shaped = false;
            bool alwaysUnlocked = true;
            std::string id;
            int w = 0, h = 0;
            std::vector<RecipeIngredientInfo> in;
            proto::ItemV4 out;
            ItemStackInfo outInfo;
            uint32_t netId = 0;
        };
        std::vector<RecipeInfo> recipes;
        perlin::recipes::Unlocks recipeUnlocks;
        bool RecipeBookUsesUnlocks() const;
        bool RecipeOutputUnlockedLocked(const RecipeInfo& recipe) const;
        std::map<int32_t, std::string> invSummaries;
        struct InvSnapshot {
            InventoryView view;
            proto::ItemV4 raw[36];
            proto::ItemV4 extra[20];
            proto::ItemV4 chest[54];
            proto::ItemV4 horse[17];
            uint64_t containerGeneration = 0, stateRevision = 0;
            perlin::inventory::PredictionJournal<kInvTotal> journal;
            const proto::ItemV4& Raw(int address) const;
            const ItemStackInfo& Info(int address) const;
        };
        uint64_t invContainerGeneration = 0;
        InvSnapshot CaptureInventoryLocked() const;
        void RecordInventoryPredictionLocked(InvSnapshot& snapshot);
        void RollbackInventoryLocked(const InvSnapshot& snapshot);
        void ForgetInventoryRequestsLocked(bool rollback);
        std::map<int32_t, InvSnapshot> invSnapshots;
        // Authoritative write generations distinguish even byte-identical
        // corrections from unrelated slot/category updates during a send.
        uint64_t itemStateRevision = 0;
        std::array<uint64_t, kInvTotal> itemSlotRevisions{};
        std::map<std::string, uint64_t, std::less<>> itemCooldownRevisions;
        bool BuildLegacyInventoryLocked(const InvSnapshot& before, proto::InventoryTransactionPacket& packet);
        int WearableSwapSlotLocked(int heldAddress, bool creative);
        int craftedRecipe = -1;
        std::atomic_flag invPumping = ATOMIC_FLAG_INIT;
        std::deque<std::function<bool(proto::ItemStackRequest&)>> invQueue;
        bool invCloseWanted = false;
        std::map<int32_t, std::chrono::steady_clock::time_point> invInFlight;
        void InvRecomputeOutputLocked();
        ItemStackInfo& InvInfoLocked(int addr);
        proto::ItemV4& InvRawLocked(int addr);
        void InvEnqueue(std::function<bool(proto::ItemStackRequest&)> op);
        bool SendCloseNow();
        void ResetContainerStateLocked();
        struct ActiveEffect {
            int id = 0;
            int amplifier = 0;
            int32_t duration = 0;
            uint64_t appliedTick = 0;
            bool ambient = false, particles = true;
        };
        std::vector<ActiveEffect> activeEffects;
        std::vector<EffectUpdate> pendingEffectUpdates;
        std::vector<ServerMovementEffect> pendingMovementEffects;
        bool inventoryOpen = false, serverClosedInventory = false, workbenchOpen = false,
             workbenchJustOpened = false;
        bool horseJustOpened = false;
        int inventoryWindow = 0;
        proto::WindowType inventoryWindowType = proto::WindowType::Inventory;
        proto::WindowType serverCloseWindowType = proto::WindowType::None;
        std::atomic<int64_t> ownInventoryAskedAt{0};
        static constexpr int32_t kFirstStackRequestId = -3;
        int32_t nextStackRequestId = kFirstStackRequestId;
        bool SendDropRequest(int slot, int count);
        std::map<int, std::string> itemNames;
        std::map<std::string, itemcooldown::Definition, std::less<>> itemCooldownDefinitions;
        itemcooldown::State itemCooldowns;
        bool ItemOnCooldownLocked(const proto::ItemV4& item,
                                  std::optional<itemcooldown::Type> action = std::nullopt) const;
        CreativeCatalog creative;
        std::map<uint32_t, proto::ItemV4> creativeRaw;
        std::map<uint64_t, proto::ItemV4> droppedRaw;
        TitleText titleText;
        void PushChat(const std::string& line);
        void PushJavaChat(java::RichChat line);
        std::mutex chatMutex;
        std::vector<java::RichChat> chatInbox;
        void PushSound(SoundRequest request);
        std::mutex soundMutex;
        std::vector<SoundRequest> soundInbox;
        std::mutex particleMutex;
        std::vector<ParticleEvent> particleInbox;
        void PushParticle(ParticleEvent event);

        bool cacheStatusSent = false;
        bool packsCompletedSent = false;
        std::atomic<int> lastRequestedChunkRadius{0};
    };

}
