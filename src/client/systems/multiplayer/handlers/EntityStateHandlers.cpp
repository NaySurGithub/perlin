#include "client/systems/multiplayer/handlers/HandlerSupport.hpp"
#include "client/systems/multiplayer/ItemNbtInfo.hpp"

namespace perlin {
    using namespace proto;
    using namespace handlers;

    void BedrockSession::RegisterEntityStateHandlers() {
        On<PlayerListPacket>([this](const PlayerListPacket& p) {
            for (const PlayerRecord& r : p.records) {
                const std::string key = UuidKey(r.uuid);
                if (r.type == PlayerRecordType::Add) {
                    auto skin = ConvertSkin(r.skinData);
                    entities.SetSkin(key, skin);
                    std::lock_guard<std::mutex> lk(tabMutex);
                    bool found = false;
                    for (TabPlayer& t : tabPlayers)
                        if (t.uuid == key) {
                            t.name = r.username;
                            t.skin = skin;
                            found = true;
                        }
                    if (!found) {
                        TabPlayer tp{key, r.username, skin};
                        tp.uid = r.entityUniqueId;
                        tabPlayers.push_back(std::move(tp));
                    }
                    for (TabPlayer& t : tabPlayers)
                        if (t.uuid == key) {
                            t.uid = r.entityUniqueId;
                            if (const auto pm = permByUid.find(t.uid); pm != permByUid.end())
                                t.perm = pm->second;
                        }
                } else {
                    entities.RemoveSkin(key);
                    std::lock_guard<std::mutex> lk(tabMutex);
                    tabPlayers.erase(std::remove_if(tabPlayers.begin(), tabPlayers.end(),
                                                    [&](const TabPlayer& t) { return t.uuid == key; }),
                                     tabPlayers.end());
                }
            }
        });

        On<PlayerSkinPacket>([this](const PlayerSkinPacket& p) {
            const std::string key = UuidKey(p.uuid);
            auto skin = ConvertSkin(p.skin);
            entities.SetSkin(key, skin, false);
            std::lock_guard<std::mutex> lk(tabMutex);
            for (TabPlayer& t : tabPlayers)
                if (t.uuid == key)
                    t.skin = skin;
        });

        On<MobEquipmentPacket>([this](const MobEquipmentPacket& p) {
            entity::Entity actor;
            if (runtimeId == 0 || p.runtimeEntityId == runtimeId || !entities.Find(p.runtimeEntityId, actor))
                return;
            std::string name;
            if (const auto it = itemNames.find(p.item.networkId);
                p.item.networkId != 0 && p.item.count != 0 && it != itemNames.end())
                name = it->second;
            if (p.windowId == WindowID::Offhand) {
                entities.SetOffHand(p.runtimeEntityId, name);
            } else if (actor.isPlayer) {
                if (p.windowId == WindowID::Inventory)
                    entities.SetPlayerEquipment(p.runtimeEntityId, p.slot, p.selectedSlot, name);
            } else if (p.slot == 0) {
                entities.SetHeld(p.runtimeEntityId, name);
            } else if (p.slot == 1) {
                entities.SetOffHand(p.runtimeEntityId, name);
            }
        });

        On<MobArmorEquipmentPacket>([this](const MobArmorEquipmentPacket& p) {
            entity::Entity actor;
            if (runtimeId == 0 || p.runtimeEntityId == runtimeId || !entities.Find(p.runtimeEntityId, actor))
                return;
            const auto nameOf = [&](const auto& item) -> std::string {
                if (const auto it = itemNames.find(item.networkId);
                    item.networkId != 0 && it != itemNames.end())
                    return it->second;
                return {};
            };
            // Leather armour's dye lives in the stack's "customColor" NBT.
            const auto colorOf = [](const auto& item) -> int64_t {
                const std::vector<uint8_t>* nbt = nullptr;
                if (const auto* with = std::get_if<proto::ItemExtraDataWithBlockingTick>(&item.extra))
                    nbt = with->nbt ? &with->nbt->nbt.bytes : nullptr;
                else if (const auto* without = std::get_if<proto::ItemExtraDataWithoutBlockingTick>(&item.extra))
                    nbt = without->nbt ? &without->nbt->nbt.bytes : nullptr;
                if (!nbt)
                    return -1;
                const ItemNbtInfo info = ParseItemNbt(*nbt);
                return info.ok && info.hasColor ? static_cast<int64_t>(static_cast<uint32_t>(info.color) & 0xFFFFFFu)
                                                : -1;
            };
            entities.SetArmor(p.runtimeEntityId, 0, nameOf(p.helmet));
            entities.SetArmor(p.runtimeEntityId, 1, nameOf(p.chestplate));
            entities.SetArmor(p.runtimeEntityId, 2, nameOf(p.leggings));
            entities.SetArmor(p.runtimeEntityId, 3, nameOf(p.boots));
            entities.SetArmorColor(p.runtimeEntityId, 0, colorOf(p.helmet));
            entities.SetArmorColor(p.runtimeEntityId, 1, colorOf(p.chestplate));
            entities.SetArmorColor(p.runtimeEntityId, 2, colorOf(p.leggings));
            entities.SetArmorColor(p.runtimeEntityId, 3, colorOf(p.boots));
            const auto body = ConvertItemStack(p.body);
            const int64_t bodyColor = body.hasColor ? static_cast<uint32_t>(body.color) & 0xffffffu : -1LL;
            entities.SetBodyArmor(p.runtimeEntityId, body.name, bodyColor, body.damage);
        });

        On<AnimatePacket>([this](const AnimatePacket& p) {
            if (p.actionId == AnimatePacketActionId::SwingArm &&
                !(runtimeId != 0 && p.runtimeEntityId == runtimeId))
                entities.Swing(p.runtimeEntityId);
            if (p.actionId == AnimatePacketActionId::CriticalHit ||
                p.actionId == AnimatePacketActionId::MagicCriticalHit) {
                entity::Entity e;
                if (!entities.Find(p.runtimeEntityId, e))
                    return;
                ParticleEvent pe;
                pe.name = p.actionId == AnimatePacketActionId::CriticalHit ? "minecraft:critical_hit_emitter"
                                                                           : "minecraft:magic_critical_hit_emitter";
                pe.x = e.pos.x;
                pe.y = e.pos.y + 1.0;
                pe.z = e.pos.z;
                PushParticle(std::move(pe));
            }
        });

        On<EntityEventPacket>([this](const EntityEventPacket& p) {
            if (p.eventId == EntityEventPacketEventId::HurtAnimation &&
                !(runtimeId != 0 && p.runtimeEntityId == runtimeId))
                entities.Hurt(p.runtimeEntityId);
            if (p.eventId == EntityEventPacketEventId::DeathAnimation &&
                !(runtimeId != 0 && p.runtimeEntityId == runtimeId))
                entities.Die(p.runtimeEntityId);

            if (p.eventId == EntityEventPacketEventId::ArmSwing &&
                !(runtimeId != 0 && p.runtimeEntityId == runtimeId))
                entities.Swing(p.runtimeEntityId);
        });

        On<UpdateAttributesPacket>([this](const UpdateAttributesPacket& p) {
            if (runtimeId == 0 || p.runtimeEntityId != runtimeId) {
                for (const PlayerAttributesEntry& a : p.attributes) {
                    entities.SetAttribute(p.runtimeEntityId, a.name, a.min, a.current, a.max);
                    if (a.name == "minecraft:health")
                        entities.SetHealth(p.runtimeEntityId, a.current);
                }
                return;
            }
            {
                std::lock_guard lk(attrMutex);
                if (!p.attributes.empty())
                    pendingAttributeUpdates.push_back({p.tick, p.attributes});
                for (const PlayerAttributesEntry& a : p.attributes) {
                    // The movement consumer compares stamped values with its
                    // saved frame before deciding whether live prediction
                    // should be replaced. Health and other actor data remain
                    // immediately available to their existing consumers.
                    if (!IsMovementAttribute(a.name))
                        ownAttributes[a.name] = a.current;
                }
            }
            for (const PlayerAttributesEntry& a : p.attributes) {
                if (a.name == "minecraft:health") {
                    const bool recent =
                        std::chrono::steady_clock::now() - lastHurtAt < std::chrono::milliseconds(250);
                    if (lastHealth >= 0.0f && a.current < lastHealth - 0.01f && a.current > 0.0f && !recent)
                        NoteHurt();
                    lastHealth = a.current;
                    std::lock_guard<std::mutex> lk(deathMutex);
                    if (a.current > 0.0f && deathPending) {
                        deathPending = false;
                        deathCause.clear();
                    } else if (a.current <= 0.0f) {
                        deathPending = true;
                    }
                }
            }
        });

        On<EntityEventPacket>([this](const EntityEventPacket& p) {
            if (runtimeId != 0 && p.runtimeEntityId == runtimeId &&
                p.eventId == EntityEventPacketEventId::ChargedItem)
                chargedItemUseReset = true;
            if (runtimeId != 0 && p.runtimeEntityId == runtimeId &&
                p.eventId == EntityEventPacketEventId::HurtAnimation)
                NoteHurt();
            if (runtimeId != 0 && p.runtimeEntityId == runtimeId &&
                p.eventId == EntityEventPacketEventId::DeathAnimation) {
                Log("bedrock", "own death animation");
                std::lock_guard<std::mutex> lk(deathMutex);
                if (lastHealth <= 0.01f)
                    deathPending = true;
            }
        });

        On<EntityEventPacket>([this](const EntityEventPacket& p) {
            const char* event = nullptr;
            const char* direct = nullptr;
            switch (p.eventId) {
            case EntityEventPacketEventId::HurtAnimation:
                event = "hurt";
                break;
            case EntityEventPacketEventId::DeathAnimation:
                event = "death";
                break;
            case EntityEventPacketEventId::ElderGuardianCurse:
                event = "elderguardian.curse";
                break;
            case EntityEventPacketEventId::EatingItem:
                event = "eat";
                break;
            case EntityEventPacketEventId::WitchDrinkPotion:
                event = "drink";
                break;
            case EntityEventPacketEventId::PlayerAddXpLevels:
                direct = "random.levelup";
                break;
            case EntityEventPacketEventId::CreeperPrimeFuse:
                direct = "random.fuse";
                break;
            case EntityEventPacketEventId::ConsumeTotem:
                direct = "random.totem";
                break;
            default:
                break;
            }
            if (!event && !direct)
                return;
            SoundRequest r;
            const bool self = runtimeId != 0 && p.runtimeEntityId == runtimeId;
            if (self && (p.eventId == EntityEventPacketEventId::EatingItem))
                return;
            if (self) {
                r.entityType = "minecraft:player";
                r.x = pose.x;
                r.y = pose.y;
                r.z = pose.z;
            } else {
                entity::Entity e;
                if (!entities.Find(p.runtimeEntityId, e))
                    return;
                r.entityType = e.type;
                r.x = static_cast<float>(e.pos.x);
                r.y = static_cast<float>(e.pos.y);
                r.z = static_cast<float>(e.pos.z);
                r.baby = e.Has(entity::flag::Baby);
            }
            if (direct) {
                r.kind = SoundRequest::Kind::Named;
                r.name = direct;
                r.entityType.clear();
            } else {
                r.kind = SoundRequest::Kind::Level;
                r.name = event;
            }
            PushSound(std::move(r));
        });

        On<SpawnParticleEffectPacket>([this](const SpawnParticleEffectPacket& p) {
            if (runtimeId == 0 || p.dimension != DimensionId())
                return;
            if (p.entityId != -1 && (uniqueId == 0 || p.entityId != uniqueId)) {
                entity::Entity actor;
                if (!entities.FindUnique(p.entityId, actor))
                    return;
            }
            ParticleEvent pe;
            pe.name = p.particleName;
            if (p.molangVariables)
                pe.molang = *p.molangVariables;
            pe.x = p.position.x;
            pe.y = p.position.y;
            pe.z = p.position.z;
            PushParticle(std::move(pe));
        });

        On<EntityEventPacket>([this](const EntityEventPacket& p) {
            if (p.eventId != EntityEventPacketEventId::ConsumeTotem)
                return;
            glm::dvec3 at{pose.x, pose.y + 0.9, pose.z};
            if (runtimeId != 0 && p.runtimeEntityId == runtimeId) {
                std::lock_guard<std::mutex> lk(worldMutex);
                screenAnimation = {kTotemScreenAnimation, std::chrono::steady_clock::now()};
            } else {
                entity::Entity e;
                if (!entities.Find(p.runtimeEntityId, e))
                    return;
                at = {e.pos.x, e.pos.y + 0.9, e.pos.z};
            }
            ParticleEvent pe;
            pe.event = 20065;
            pe.x = at.x;
            pe.y = at.y;
            pe.z = at.z;
            PushParticle(std::move(pe));
        });

        On<SetEntityLinkPacket>([this](const SetEntityLinkPacket& p) {
            if (state != State::InGame)
                return;
            std::lock_guard lock(entityLinkMutex);
            entityLinks.push_back(p.link);
        });
    }

    void BedrockSession::ProcessEntityLinks() {
        std::lock_guard lock(entityLinkMutex);
        if (state == State::InGame)
            for (const auto& link : entityLinks)
                ApplyEntityLink(link);
        entityLinks.clear();
    }

    void BedrockSession::ClearEntityLinks() {
        std::lock_guard lock(entityLinkMutex);
        entityLinks.clear();
    }

    void BedrockSession::ApplyEntityLink(const proto::Link& link) {
        const int64_t rider = link.riderEntityId;
        if (link.type > 2 || rider == 0 || link.riddenEntityId == 0 || rider == link.riddenEntityId)
            return;
        entity::Entity vehicle;
        if (!entities.FindUnique(link.riddenEntityId, vehicle))
            return;
        const bool localRider = runtimeId != 0 && rider == static_cast<int64_t>(uniqueId);
        entity::Entity actor;
        if (!localRider && !entities.FindUnique(rider, actor))
            return;
        const int64_t current = localRider ? ridingUid.load() : actor.vehicleUid;
        const bool mounting = link.type != 0;
        const bool alreadyRiding = current == link.riddenEntityId;
        if (mounting == alreadyRiding)
            return;
        const int64_t next = mounting ? link.riddenEntityId : 0;
        entities.SetVehicle(rider, next);
        if (mounting && std::isfinite(link.angularVelocity))
            entities.SetVehicleAngularVelocity(vehicle.runtimeId, link.angularVelocity);
        if (localRider) {
            ridingUid = next;
            ridingDriver = link.type == 1;
            if (!mounting) {
                predictedVehicleRuntime = 0;
                std::lock_guard lock(vehicleCorrectionMutex);
                vehicleCorrections.clear();
            }
        }
        Log("bedrock", "link rider={} vehicle={} type={}", rider, link.riddenEntityId, int(link.type));
    }
}
