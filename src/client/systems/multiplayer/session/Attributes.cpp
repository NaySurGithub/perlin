#include "client/systems/multiplayer/GameSession.hpp"

namespace perlin {
float GameSession::MovementSpeedAttribute() const {
            std::lock_guard lock(attrMutex);
            const auto it = ownAttributes.find("minecraft:movement");
            return it == ownAttributes.end() ? 0.1f : it->second;
        }

GameSession::MovementAttributeState GameSession::CaptureMovementAttribute() const {
            std::lock_guard lock(attrMutex);
            return movementState;
        }

std::array<bool, 4> GameSession::MovementAttributePresence() const {
            std::lock_guard lock(attrMutex);
            return {ownAttributes.contains("minecraft:movement"),
                    ownAttributes.contains("minecraft:underwater_movement"),
                    ownAttributes.contains("minecraft:lava_movement"),
                    ownAttributes.contains("minecraft:air_drag_modifier")};
        }

bool GameSession::IsMovementAttribute(std::string_view name) {
            return name == "minecraft:movement" || name == "minecraft:underwater_movement" ||
                   name == "minecraft:lava_movement" || name == "minecraft:air_drag_modifier";
        }

std::vector<GameSession::AttributeUpdate> GameSession::TakeAttributeUpdates() {
            std::lock_guard lock(attrMutex);
            std::vector<AttributeUpdate> updates;
            updates.swap(pendingAttributeUpdates);
            return updates;
        }

std::vector<GameSession::FreezeUpdate> GameSession::TakeFreezeUpdates() {
            std::lock_guard lock(attrMutex);
            std::vector<FreezeUpdate> updates;
            updates.swap(freezeUpdates);
            return updates;
        }

std::optional<proto::PlayerAttributesEntry> GameSession::MovementAttribute() const {
            std::lock_guard lock(attrMutex);
            return movementAttribute;
        }

bool GameSession::ServerSprinting() const {
            std::lock_guard lock(attrMutex);
            return (ownFlagWords[0] & proto::FlagsMetadataFlags1::Sprinting) != 0;
        }

bool GameSession::ServerSwimming() const {
            std::lock_guard lock(attrMutex);
            return (ownFlagWords[0] & proto::FlagsMetadataFlags1::Swimming) != 0;
        }

std::array<float, 2> GameSession::ActorSize() const {
            std::lock_guard lock(attrMutex);
            return {ownWidth * ownScale, ownHeight * ownScale};
        }

float GameSession::OwnScale() const {
            std::lock_guard lock(attrMutex);
            return ownScale;
        }

float GameSession::UnderwaterMovementSpeedAttribute() const {
            std::lock_guard lock(attrMutex);
            const auto it = ownAttributes.find("minecraft:underwater_movement");
            return it == ownAttributes.end() ? 0.02f : it->second;
        }

float GameSession::LavaMovementSpeedAttribute() const {
            std::lock_guard lock(attrMutex);
            const auto it = ownAttributes.find("minecraft:lava_movement");
            return it == ownAttributes.end() ? 0.02f : it->second;
        }

std::optional<float> GameSession::AirDragAttribute() const {
            std::lock_guard lock(attrMutex);
            const auto it = ownAttributes.find("minecraft:air_drag_modifier");
            return it == ownAttributes.end() ? std::nullopt : std::optional<float>(it->second);
        }

void GameSession::ArmPredictionSync() {
            if (predictionSyncCountdown < 0)
                predictionSyncCountdown = 200;
        }

bool GameSession::Initialized() const { return initializedSent && !spawnPlacementPending.load(); }

void GameSession::NoteBrokenSupport(int x, int y, int z, std::vector<std::pair<int, uint16_t>> above) {
            std::lock_guard lock(supportMutex);
            brokenSupports.push_back({x, y, z, std::move(above), std::chrono::steady_clock::now()});
        }

void GameSession::QueueInputFlag(uint32_t flag) {
            std::lock_guard lock(pendingInputMutex);
            pendingInputFlags.push_back(flag);
        }

std::vector<GameSession::ScriptMessage> GameSession::TakeScriptMessages() {
            std::lock_guard<std::mutex> lk(scriptMutex);
            return scriptMessages.Take();
        }

float GameSession::TransportPingMs() const { return transportPingMs.load(std::memory_order_relaxed); }

uint64_t GameSession::PacketsSent() const { return networkStats.txPackets; }

uint64_t GameSession::BytesSent() const { return networkStats.txBytes; }

uint64_t GameSession::BytesReceived() const { return networkStats.rxBytes; }

std::vector<std::string> GameSession::ItemNameList() {
            std::lock_guard<std::mutex> lk(statusMutex);
            std::vector<std::string> out;
            out.reserve(itemNames.size());
            for (const auto& [id, name] : itemNames)
                out.push_back(name);
            return out;
        }

uint64_t GameSession::PacketsReceived() const { return networkStats.diagPackets; }
}
