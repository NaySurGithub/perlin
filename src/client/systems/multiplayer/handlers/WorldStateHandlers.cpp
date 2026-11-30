#include "client/systems/multiplayer/handlers/HandlerSupport.hpp"
#include "util/SimClock.hpp"

namespace perlin {
    using namespace proto;
    using namespace handlers;

    void BedrockSession::RegisterWorldStateHandlers() {
        On<NetworkChunkPublisherUpdatePacket>([this](const NetworkChunkPublisherUpdatePacket& p) {
            if (runtimeId == 0)
                return;
            const int cx = p.coordinates.x >> 4;
            const int cz = p.coordinates.z >> 4;
            const int radius = static_cast<int>((uint64_t{p.radius} + 15) / 16);
            viewCenterChunk[0] = cx;
            viewCenterChunk[1] = cz;
            viewRadiusChunks = radius;
            static int logged = 0;
            if (logged++ < 6)
                Log("chunk", "publisher centre ({},{},{}) radius {} blocks, {} server-built chunks listed",
                    p.coordinates.x, p.coordinates.y, p.coordinates.z, p.radius, p.savedChunks.size());
            if (radius > 0)
                PruneChunks(cx, cz, radius + 2);
        });

        On<DimensionDataPacket>([](const DimensionDataPacket& p) {
            for (const DimensionDataPacketDefinitionsEntry& d : p.definitions) {
                const int id = d.id.contains("nether") ? 1 : d.id.contains("end") ? 2 : 0;
                Log("chunk", "dimension {} minY={} height={}", d.id, d.minY, d.heightRange);
                ChunkCodec::SetDimension(id, d.minY, d.heightRange);
            }
        });

        On<ChunkRadiusUpdatePacket>([this](const ChunkRadiusUpdatePacket& p) {
            if (runtimeId == 0)
                return;
            grantedRadius = p.chunkRadius;
            Log("chunk", "server granted chunk radius {} (asked {})", p.chunkRadius, chunkRadius);
            if (p.chunkRadius < chunkRadius)
                Log("chunk",
                    "the server limits the view distance to {} chunks; LODs can only show terrain the server "
                    "sends",
                    p.chunkRadius);
        });

        On<ItemRegistryPacket>([this](const ItemRegistryPacket& p) {
            if (p.itemstates.empty()) {
                std::lock_guard lock(statusMutex);
                if (!itemNames.empty()) {
                    Log("items", "ignoring an empty item registry");
                    return;
                }
            }
            std::map<std::string, itemcooldown::Definition, std::less<>> cooldowns;
            Log("items", "server defines {} custom items", RegisterCustomItems(p.itemstates, cooldowns));
            {
                std::lock_guard lock(statusMutex);
                itemCooldownDefinitions = std::move(cooldowns);
                itemNames.clear();
                for (const ItemstatesEntry& item : p.itemstates)
                    itemNames[item.runtimeId] = item.name;
                const auto rename = [this](ItemStackInfo& info) {
                    if (info.name != "minecraft:unknown")
                        return;
                    if (const auto it = itemNames.find(info.networkId); it != itemNames.end())
                        info.name = it->second;
                };
                InventoryView& v = inventory;
                for (std::span<ItemStackInfo> group :
                     {std::span<ItemStackInfo>(v.hotbar), std::span<ItemStackInfo>(v.main),
                      std::span<ItemStackInfo>(v.armor), std::span<ItemStackInfo>(v.craft),
                      std::span<ItemStackInfo>(v.work), std::span<ItemStackInfo>(v.horse),
                      std::span<ItemStackInfo>(v.chest)})
                    for (ItemStackInfo& info : group)
                        rename(info);
                rename(v.offhand);
                rename(v.output);
                rename(v.cursor);
            }
            int32_t shield = -1;
            for (const ItemstatesEntry& item : p.itemstates)
                if (item.name == "minecraft:shield") {
                    shield = item.runtimeId;
                    break;
                }
            shieldItemId.store(shield, std::memory_order_relaxed);
            net::context::UpdateBoundShieldItemID(shield);
            net::context::SetShieldItemID(shield);
        });

        On<SetTimePacket>([this](const SetTimePacket& p) {
            Log("bedrock", "SetTime {}", p.time);
            NoteTime(p.time);
        });

        On<SyncWorldClocksPacket>([this](const SyncWorldClocksPacket& p) {
            std::lock_guard lock(timeMutex);
            if (worldClocks.empty())
                return;

            const auto now = SimClock::Now();
            switch (p.payloadType) {
            case SyncWorldClocksPacketPayloadType::SyncState:
                for (const auto& state : p.syncStates) {
                    const auto existing = worldClocks.find(state.clockId);
                    if (existing == worldClocks.end())
                        continue;
                    WorldClock& clock = existing->second;
                    const auto elapsed = static_cast<int64_t>(ElapsedClockTicksLocked(clock, now));
                    if (clock.time && *clock.time + elapsed == state.time && clock.paused == state.paused)
                        continue;
                    clock.time = state.time;
                    clock.paused = state.paused;
                    clock.updatedAt = now;
                }
                break;
            case SyncWorldClocksPacketPayloadType::InitializeRegistry:
                for (const auto& incoming : p.clocks) {
                    auto& clock = worldClocks[incoming.id];
                    clock = {.name = incoming.name, .time = incoming.time,
                             .paused = incoming.paused, .updatedAt = now};
                    for (const auto& marker : incoming.timeMarkers)
                        clock.markers.insert_or_assign(marker.id, marker);
                }
                break;
            case SyncWorldClocksPacketPayloadType::AddTimeMarker: {
                const auto clock = worldClocks.find(p.addClockId);
                if (clock != worldClocks.end())
                    for (const auto& marker : p.addTimeMarkers)
                        clock->second.markers.insert_or_assign(marker.id, marker);
                break;
            }
            case SyncWorldClocksPacketPayloadType::RemoveTimeMarker: {
                const auto clock = worldClocks.find(p.removeClockId);
                if (clock != worldClocks.end())
                    for (const auto markerId : p.removeTimeMarkerIds)
                        clock->second.markers.erase(markerId);
                break;
            }
            }
        });

        On<ChangeDimensionPacket>([this](const ChangeDimensionPacket& p) {
            entities.Clear();
            Log("bedrock", "ChangeDimension {} -> {} pos=({},{},{})", dimensionId.load(), p.dimension,
                p.position.x, p.position.y, p.position.z);
            dimensionId = p.dimension;
            ResetWorldForDimension();
            if (SaneWorldPos(p.position.x, p.position.y, p.position.z)) {
                pose = {p.position.x, p.position.y, p.position.z, pose.yaw,
                        pose.pitch,   pose.headYaw, false,        true};
                haveLastAuthPos = false;
                ServerMotion motion;
                motion.poseChanged = true;
                motion.teleport = true;
                motion.hasVelocity = true;
                QueueServerMotion(motion);
            }
            dimAckSince = std::chrono::steady_clock::now();
            dimAckPending = true;
            if (runtimeId != 0 && !DeathPending() && GetVitals().health > 0.0f)
                ScheduleLoadingScreenStart(p.loadingScreenId);
        });

        On<PlaySoundPacket>([this](const PlaySoundPacket& p) {
            if (runtimeId == 0)
                return;
            SoundRequest r;
            r.kind = SoundRequest::Kind::Named;
            r.name = p.name;
            r.x = static_cast<float>(p.coordinates.x) / 8.0f;
            r.y = static_cast<float>(p.coordinates.y) / 8.0f;
            r.z = static_cast<float>(p.coordinates.z) / 8.0f;
            r.volume = p.volume;
            r.pitch = p.pitch;
            r.bypassListenerRangeCheck = p.bypassListenerRangeCheck;
            r.serverInitiated = true;
            r.handle = p.handle;
            r.loopCount = p.loopCount;
            r.playbackPositionSeconds = p.playbackPositionSeconds;
            PushSound(std::move(r));
        });

        On<StopSoundPacket>([this](const StopSoundPacket& p) {
            SoundRequest r;
            r.kind = SoundRequest::Kind::Stop;
            r.name = p.name;
            r.stopAll = p.stopAll;
            r.stopMusic = p.stopMusicLegacy;
            PushSound(std::move(r));
        });

        On<LevelSoundEventPacket>([this](const LevelSoundEventPacket& p) {
            if (runtimeId == 0 || state != State::InGame)
                return;
            SoundRequest r;
            r.kind = SoundRequest::Kind::Level;
            r.name = p.soundId;
            r.x = p.position.x;
            r.y = p.position.y;
            r.z = p.position.z;
            r.extra = p.extraData;
            r.entityType = p.entityType;
            r.baby = p.isBabyMob;
            r.global = p.isGlobal;
            if (!p.fireAtPosition) {
                PushSound(std::move(r));
                return;
            }

            entity::Entity actor;
            uint64_t soundActor = runtimeId;
            if (!haveWorldSpawn || p.entityUniqueId != uniqueId) {
                if (!entities.FindUnique(p.entityUniqueId, actor))
                    return;
                soundActor = actor.runtimeId;
            }
            const auto& fireAt = *p.fireAtPosition;
            std::lock_guard lock(soundMutex);
            auto& queue = synchronizedSounds[p.entityUniqueId];
            if (queue.size() == 10)
                queue.pop_front();
            queue.push_back({std::move(r), {fireAt.x, fireAt.y, fireAt.z}, soundActor});
        });

        On<AvailableCommandsPacket>([this](const AvailableCommandsPacket& p) {
            using VT = AvailableCommandsPacketCommandDataEntryOverloadsEntryParametersEntryValueType;
            std::vector<ui::CommandInfo> list;
            list.reserve(p.commandData.size());
            for (const auto& c : p.commandData) {
                ui::CommandInfo info;
                info.name = c.name;
                info.description = c.description;
                for (const auto& o : c.overloads) {
                    std::vector<ui::CommandParam> params;
                    for (const auto& a : o.parameters) {
                        ui::CommandParam cp;
                        cp.name = a.parameterName;
                        cp.optional = a.optional;
                        const uint16_t flags = static_cast<uint16_t>(a.enumType);
                        const size_t index = static_cast<uint16_t>(a.valueType);
                        if (flags ==
                            static_cast<uint16_t>(
                                AvailableCommandsPacketCommandDataEntryOverloadsEntryParametersEntryEnumType::
                                    SoftEnum)) {
                            if (index < p.dynamicEnums.size()) {
                                cp.values = p.dynamicEnums[index].values;
                                cp.softEnum = p.dynamicEnums[index].name;
                            }
                        } else if (flags & 0x20) {
                            if (index < p.enums.size())
                                for (const uint32_t v : p.enums[index].values)
                                    if (v < p.enumValues.size())
                                        cp.values.push_back(p.enumValues[v]);
                        } else if (a.valueType == VT::Target || a.valueType == VT::WildcardTarget) {
                            cp.target = true;
                        }
                        params.push_back(std::move(cp));
                    }
                    info.overloads.push_back(std::move(params));
                }
                list.push_back(std::move(info));
            }
            std::lock_guard lock(commandMutex);
            commands = std::move(list);
            commandVersion++;
        });
    }
}
