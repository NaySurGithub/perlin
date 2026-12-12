#include "client/systems/multiplayer/GameSession.hpp"
#include "network/java/JavaChunks.hpp"
#include "network/java/1.12.2/Java1122SessionWire.hpp"
#include "network/java/1.12.2/Java1122Registry.hpp"
#include "client/systems/multiplayer/java/shared/JavaSessionInternal.hpp"
#include "network/java/JavaChat.hpp"
#include "network/java/JavaLegacyText.hpp"
#include "network/java/JavaEntityMetadata.hpp"
#include "network/java/JavaLegacyBlocks.hpp"
#include "network/java/JavaTarget.hpp"
#include "network/java/JavaWorldEvents.hpp"
#include "network/java/JavaWire.hpp"
#include "util/JsonValue.hpp"
#include "util/Log.hpp"
#include "world/level/block/BlockPalette.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "client/systems/multiplayer/java/shared/PacketSupport.hpp"

namespace perlin {
    using namespace java_session_detail;

    bool GameSession::DecodeJavaPlayerPacket(uint32_t id, java::Reader& in) {
        switch (id) {
        case 0x00: {
            java::Writer p;
            p.Var(in.Var());
            return in.ok && SendJava(0, p);
        }
        case 0x01: { // Join Game
            const auto eid = in.U32();
            auto mode = in.U8();
            int dim = IsJava1122() ? std::bit_cast<int32_t>(in.U32()) : static_cast<int8_t>(in.U8());
            int difficulty = in.U8();
            in.U8();
            auto type = in.String(64);
            in.U8();
            if (!in.ok)
                return false;
            // GameType.getByID(mode & ~8): unknown ids are Survival.
            const int baseMode = mode & ~8;
            const int joinType = baseMode == 3 ? 6 : (baseMode >= 0 && baseMode <= 2 ? baseMode : 0);
            runtimeId = eid;
            uniqueId = eid;
            hardcore = (mode & 8) != 0;
            isFlying = false;
            JavaApplyGameType(joinType);
            javaPlay.skyLight = dim == 0;
            javaPlay.wireDimension = dim;
            dimensionId = Dimension(dim);
            flatWorld = type == "flat";
            ridingUid = 0;
            ridingDriver = false;
            javaPassengerIndex = javaPassengerCount = 0;
            javaPlay.cameraEntity = 0;
            {
                std::lock_guard lock(worldMutex);
                world.known = true;
                world.difficulty = difficulty;
                world.worldGameMode = gameType;
            }
            playerName = JavaTransport()->Username();
            playerUuid = java::CanonicalUuid(JavaTransport()->UUID());
            entities.SetSelf(runtimeId, playerUuid);
            {
                std::lock_guard lock(tabMutex);
                auto textures = javaPlay.ownTextures.value_or(java::Textures{});
                if (!javaPlay.ownTextures)
                    textures.slim = java::DefaultSlim(playerUuid);
                QueueJavaSkin(playerUuid, textures);
            }
            worldSerial = NextJavaWorld();
            javaPlay.joined = true;
            JavaSendClientSettings();
            java::Writer brand;
            brand.String("MC|Brand");
            brand.String("vanilla");
            SendJava(0x17, brand);
            return true;
        }
        case 0x02: {
            auto text = java::ReadRichChat(in.String());
            uint8_t where = in.U8();
            if (in.ok) {
                if (where == 2) {
                    std::lock_guard lock(statusMutex);
                    titleText.SetAction(text.text, TitleText::Clock::now());
                } else
                    PushJavaChat(std::move(text));
            }
            return in.ok;
        }
        case 0x03: {
            serverTick = in.U64();
            auto ticks = static_cast<int64_t>(in.U64());
            if (in.ok) {
                NoteTime(ticks == INT64_MIN ? 0 : std::abs(ticks));
                SetDayCycle(ticks >= 0);
            }
            return in.ok;
        }
        case 0x05: {
            int x, y, z;
            in.Position(x, y, z);
            if (in.ok) {
                worldSpawn[0] = x;
                worldSpawn[1] = y;
                worldSpawn[2] = z;
                haveWorldSpawn = true;
            }
            return in.ok;
        }
        case 0x06: {
            float health = in.F32();
            auto hunger = static_cast<int32_t>(in.Var());
            float saturation = in.F32();
            if (!in.ok)
                return false;
            if (!std::isfinite(health))
                health = 0;
            if (!std::isfinite(saturation))
                saturation = 0;
            {
                std::lock_guard lock(statusMutex);
                vitals.health = health;
                vitals.hunger = float(hunger);
                vitals.saturation = saturation;
                vitals.known = true;
            }
            if (health <= 0) {
                std::lock_guard lock(deathMutex);
                deathCause = "";
                deathPending = true;
            }
            return true;
        }
        case 0x07: { // Respawn, including proxy dimension switches on the same connection.
            const int dim = static_cast<int32_t>(in.U32());
            const auto difficulty = in.U8();
            const auto mode = in.U8();
            const auto type = in.String(16 * 4);
            if (!in.ok || in.Remaining())
                return false;
            const bool dimensionChanged = javaPlay.wireDimension != dim;
            Log("java", "respawn dimension {} -> {} (reload={})", javaPlay.wireDimension, dim,
                dimensionChanged);
            initializedSent = false;
            gotSpawn = false;
            haveStartPos = false;
            {
                std::lock_guard lock(crackMutex);
                crackStates.clear();
            }
            DropFormsForWorldChange();
            ResetJavaPlayExtras(false);
            // Compare the wire IDs, not the three render dimensions: proxy IDs can map to the same render dimension.
            // A normal same-dimension death keeps the existing WorldClient, just as vanilla does.
            if (dimensionChanged) {
                netLevel.Clear();
                blockEntities.Clear();
                entities.Clear();
                entities.SetSelf(runtimeId, playerUuid);
                haveWorldSpawn = false;
                for (const auto& [uuid, texture] : javaPlay.skinRequests) {
                    if (auto cached = javaPlay.skinCache.find(SkinCacheKey(texture));
                        cached != javaPlay.skinCache.end())
                        entities.SetSkin(uuid, cached->second);
                }
            }
            serverMotions.clear();
            // Minecraft.setDimensionAndSpawnPlayer creates a new EntityPlayerSP: empty inventory,
            // hotbar slot 0, a new player container, default attributes and no vehicle. The
            // controller (and the hotbar slot it last reported) is kept.
            {
                std::lock_guard lock(statusMutex);
                const bool wasOpen = inventoryOpen || javaPlay.inventory.window;
                ResetJavaWindowLocked();
                javaPlay.inventory.ResetPlayer();
                javaPlay.creativeSnapshot = {};
                inventory.selected = 0;
                javaPlay.slotViewCache = {};
                SyncJavaInventoryLocked();
                javaPlay.serverClosed = wasOpen;
                activeEffects.clear();
                javaPlay.cooldowns1122.clear();
                vitals.maxHealth = 20;
            }
            {
                std::lock_guard lock(attrMutex);
                ownAttributes["minecraft:movement"] = 0.1f;
                javaPlay.movementAttribute = {};
                javaPlay.attackCooldown = {};
                ownFlagWords[0] &= ~(uint64_t(entity::flag::Gliding) | uint64_t(entity::flag::UsingItem));
                serverUsingItem = false;
                serverStoppedUsingItem = false;
            }
            javaPlay.sprintState = -1;
            ridingUid = 0;
            ridingDriver = false;
            javaPassengerIndex = javaPassengerCount = 0;
            javaPlay.cameraEntity = 0;
            SetJavaSleeping(runtimeId, false);
            pose = {};
            javaSession->ResetMovement();
            javaPlay.position = {};
            javaPlay.sentSprint = javaPlay.sentSneak = false;
            javaPlay.skyLight = dim == 0;
            javaPlay.wireDimension = dim;
            dimensionId = Dimension(dim);
            flatWorld = type == "flat";
            isFlying = false;
            JavaApplyGameType(mode == 3 ? 6 : (mode <= 2 ? static_cast<int>(mode) : 0));
            worldSerial = NextJavaWorld();
            {
                std::lock_guard lock(worldMutex);
                world.difficulty = difficulty;
                world.worldGameMode = gameType;
            }
            {
                std::lock_guard lock(deathMutex);
                deathPending = false;
            }
            return true;
        }
        case 0x08: { // NetHandlerPlayClient.handlePlayerPosLook (relative to the current client pose).
            java::PositionLook previous{javaPlay.position, pose.yaw, pose.pitch, 0};
            java::session::Correction correction;
            if (!javaPlay.joined || !javaSession->ReadCorrection(in, previous, correction))
                return false;
            const auto& next = correction.pose;
            const auto [x, y, z] = next.position;
            // Entity.setPositionAndRotation stores yaw % 360 and pitch % 360 (Java float remainder).
            const float yaw = std::fmod(next.yaw, 360.0f), pitch = std::fmod(next.pitch, 360.0f);
            const bool initial = !pose.known;
            javaPlay.position = next.position;
            pose = {float(x), float(y), float(z), yaw, pitch, yaw, pose.onGround, true};
            if (initial) {
                startPos[0] = float(x);
                startPos[1] = float(y);
                startPos[2] = float(z);
                haveStartPos = true;
            }
            ServerMotion motion;
            motion.poseChanged = true;
            motion.teleport = true;
            motion.hasRotation = true;
            motion.pos[0] = x;
            motion.pos[1] = y;
            motion.pos[2] = z;
            motion.yaw = yaw;
            motion.pitch = pitch;
            motion.javaRelativeAxes = next.relative & 7;
            QueueServerMotion(motion);
            // The reply is sent immediately and does not update the reported position used by
            // onUpdateWalkingPlayer, so the next tick still compares against the old values.
            correction.pose.yaw = yaw;
            correction.pose.pitch = pitch;
            if (!javaSession->SendCorrection(correction))
                return false;
            gotSpawn = true;
            initializedSent = true;
            state = State::InGame;
            if (initial)
                Log("java", "initial position acknowledged in dimension {} ({} columns received)",
                    javaPlay.wireDimension, chunksReceived.load());
            return true;
        }
        case 0x09: {
            const int slot = static_cast<int8_t>(in.U8());
            if (!in.ok)
                return false;
            if (slot >= 0 && slot < 9) {
                std::lock_guard lock(statusMutex);
                inventory.selected = slot;
            }
            return true;
        }
        case 0x04: {
            auto eid = in.Var();
            int slot = IsJava1122() ? static_cast<int>(in.Var()) : static_cast<int16_t>(in.U16());
            java::Slot item;
            if (!java::ReadSlot(in, item))
                return false;
            auto name = IsJava1122() ? java::v1122::ItemName(item.id, item.damage)
                                     : java::ItemName(item.id, item.damage);
            if (slot == 0)
                entities.SetHeld(eid, name, item.damage);
            else if (IsJava1122() && slot == 1) {
                entities.SetOffHand(eid, name, item.damage);
            } else if (slot >= (IsJava1122() ? 2 : 1) && slot <= (IsJava1122() ? 5 : 4)) {
                auto details = java::DescribeSlot(item);
                entities.SetArmor(eid, (IsJava1122() ? 5 : 4) - slot, name, details.color,
                                  !details.enchants.empty());
            }
            return true;
        }
        default:
            return false;
        }
    }
}
