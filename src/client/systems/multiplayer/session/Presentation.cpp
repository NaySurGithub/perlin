#include "client/systems/multiplayer/GameSession.hpp"

namespace perlin {
uint32_t GameSession::CommandsVersion() const {
            std::lock_guard<std::mutex> lk(commandMutex);
            return commandVersion;
        }

std::vector<ui::CommandInfo> GameSession::Commands() const {
            std::lock_guard<std::mutex> lk(commandMutex);
            return commands;
        }

std::vector<GameSession::TabPlayer> GameSession::PlayerList() const {
            std::lock_guard<std::mutex> lk(tabMutex);
            return tabPlayers;
        }

std::pair<std::string, std::string> GameSession::JavaTabDecoration() const {
            std::lock_guard lock(tabMutex);
            return {javaTabHeader, javaTabFooter};
        }

std::vector<GameSession::TabPlayer> GameSession::JavaTabPlayers() const {
            auto players = PlayerList();
            std::lock_guard lock(serverUi.mutex);
            auto key = [&](const TabPlayer& p) {
                auto* team = javaPlay.teams.Find(p.name);
                return std::tuple(p.javaGameMode == 3, team ? team->id : std::string{}, p.name);
            };
            std::ranges::stable_sort(players, [&](const auto& a, const auto& b) { return key(a) < key(b); });
            for (auto& p : players)
                if (!p.javaDisplayName)
                    p.javaDisplayName = javaPlay.teams.Format(p.name);
            return players;
        }

std::vector<std::string> GameSession::PlayerNames() const {
            std::lock_guard<std::mutex> lk(tabMutex);
            std::vector<std::string> out;
            out.reserve(tabPlayers.size());
            for (const auto& p : tabPlayers)
                out.push_back(p.name);
            return out;
        }

bool GameSession::DeathPending() const {
            std::lock_guard<std::mutex> lk(deathMutex);
            return deathPending;
        }

void GameSession::ClearDeath() {
            std::lock_guard<std::mutex> lk(deathMutex);
            deathPending = false;
        }

std::string GameSession::DeathCause() const {
            std::lock_guard<std::mutex> lk(deathMutex);
            return deathCause;
        }

bool GameSession::HaveBlockPos() const { return haveBlockPos; }

bool GameSession::IsEmbeddedPaused() const { return embeddedPaused.load(); }

GameSession::ScreenAnimation GameSession::TakeScreenAnimation() {
            std::lock_guard<std::mutex> lk(worldMutex);
            return std::exchange(screenAnimation, ScreenAnimation{});
        }

bool GameSession::TakeCreditsRequest() { return creditsRequested.exchange(false); }

GameSession::AdventureSettings GameSession::Adventure() const {
            std::lock_guard<std::mutex> lk(worldMutex);
            return adventure;
        }

GameSession::WorldSettings GameSession::World() const {
            std::lock_guard<std::mutex> lk(worldMutex);
            return world;
        }

int GameSession::OwnPermission() const {
            std::lock_guard<std::mutex> lk(tabMutex);
            const auto it = permByUid.find(uniqueId);
            return it == permByUid.end() ? -1 : it->second;
        }

int GameSession::DimensionId() const { return dimensionId; }

bool GameSession::DimensionChanging() const { return dimAckPending.load(); }

uint32_t GameSession::HurtCount() const { return hurtCounter.load(); }

GameSession::HurtSource GameSession::LatestHurtSource() const {
            std::lock_guard lock(hurtMutex);
            return hurtSource;
        }

float GameSession::RainTarget() const { return rainTarget; }

float GameSession::ThunderTarget() const { return thunderTarget; }

void GameSession::GetBlockPos(int out[3]) const {
            out[0] = lastBlockPos[0];
            out[1] = lastBlockPos[1];
            out[2] = lastBlockPos[2];
        }

bool GameSession::GetSpawn(float out[3]) const {
            if (!pose.known)
                return false;
            out[0] = pose.x;
            out[1] = pose.y;
            out[2] = pose.z;
            return true;
        }

void GameSession::SetPacketHandler(PacketHandler h) { onPacket = std::move(h); }

void GameSession::SetDroppedPackets(std::vector<uint32_t> ids) {
            std::lock_guard<std::mutex> lk(dropMutex);
            dropped.assign(ids.begin(), ids.end());
            dropActive.store(!dropped.empty(), std::memory_order_release);
        }

std::vector<std::pair<uint32_t, uint32_t>> GameSession::PacketCounts() {
            std::lock_guard<std::mutex> lk(networkStats.idCountMutex);
            std::vector<std::pair<uint32_t, uint32_t>> out;
            out.reserve(networkStats.idCounts.size());
            for (const auto& [id, n] : networkStats.idCounts)
                out.emplace_back(id, static_cast<uint32_t>(n));
            return out;
        }

bool GameSession::SendRaw(uint32_t id, const std::vector<uint8_t>& body) {
            const net::context::ScopedSettings codecScope(PacketCodecSettings());
            return Transmit(id, body, true);
        }

void GameSession::SetDroppedOutgoing(std::vector<uint32_t> ids) {
            std::lock_guard<std::mutex> lk(dropMutex);
            droppedOut.assign(ids.begin(), ids.end());
            dropOutActive.store(!droppedOut.empty(), std::memory_order_release);
        }

void GameSession::SetRecordTap(RecordTap t) {
            std::lock_guard<std::mutex> lk(tapMutex);
            recordTap = std::move(t);
            tapActive.store(static_cast<bool>(recordTap), std::memory_order_release);
        }
}
