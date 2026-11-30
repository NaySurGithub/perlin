#include "client/systems/multiplayer/handlers/HandlerSupport.hpp"
#include "client/systems/multiplayer/ItemNbtInfo.hpp"
#include "util/Json.hpp"

#include <limits>

namespace perlin {
    using namespace proto;
    using namespace handlers;

    namespace {
        bool SkinGeometryMatches(const Skin& skin) {
            const auto patch = json::Document::Parse(skin.skinResourcePack);
            const std::string name = patch ? patch->root()["geometry"]["default"].str() : std::string{};
            if (name.empty())
                return true;

            const auto geometry = json::Document::Parse(skin.geometryData);
            if (!geometry || geometry->root().empty())
                return EqualsIgnoreCase(name, "geometry.humanoid.custom") ||
                       EqualsIgnoreCase(name, "geometry.humanoid.customSlim");

            const auto definitions = geometry->root();
            for (const auto entry : definitions["minecraft:geometry"].items()) {
                const auto id = entry["description"]["identifier"];
                if (id.isString() && EqualsIgnoreCase(id.str(), name))
                    return true;
            }
            for (const auto entry : definitions.members()) {
                if (EqualsIgnoreCase(entry.key, name))
                    return true;
            }
            return false;
        }
    }

    void BedrockSession::RegisterEntityStateHandlers() {
        On<SetLastHurtByPacket>([this](const SetLastHurtByPacket& p) {
            if (runtimeId == 0)
                return;
            std::lock_guard lock(statusMutex);
            vitals.lastHurtByType = p.entityType;
        });

        On<PlayerListPacket>([this](const PlayerListPacket& p) {
            if (state != State::InGame || runtimeId == 0)
                return;
            for (const PlayerRecord& r : p.records) {
                const std::string key = UuidKey(r.uuid);
                if (r.type == PlayerRecordType::Add) {
                    auto skin = ConvertSkin(r.skinData);
                    entities.SetSkin(key, skin);
                    std::lock_guard<std::mutex> lk(tabMutex);
                    const auto permission = permByUid.find(r.entityUniqueId);
                    TabPlayer entry{key, r.username, std::move(skin), r.entityUniqueId,
                                    permission != permByUid.end() ? permission->second : -1};
                    const auto existing = std::ranges::find(tabPlayers, key, &TabPlayer::uuid);
                    if (existing == tabPlayers.end())
                        tabPlayers.push_back(std::move(entry));
                    else
                        *existing = std::move(entry);
                    if (uniqueId != 0 && r.entityUniqueId == uniqueId)
                        ownRosterName = r.username;
                } else if (r.type == PlayerRecordType::Remove) {
                    entities.RemoveSkin(key);
                    std::lock_guard<std::mutex> lk(tabMutex);
                    std::erase_if(tabPlayers, [&](const TabPlayer& t) { return t.uuid == key; });
                }
            }
        });

        On<PlayerSkinPacket>([this](const PlayerSkinPacket& p) {
            if (runtimeId == 0 || state != State::InGame)
                return;
            const std::string key = UuidKey(p.uuid);
            std::shared_ptr<const entity::SkinData> skin;
            {
                std::lock_guard lock(tabMutex);
                const auto player = std::ranges::find(tabPlayers, key, &TabPlayer::uuid);
                if (player == tabPlayers.end() || !SkinGeometryMatches(p.skin))
                    return;
                skin = ConvertSkin(p.skin);
                player->skin = skin;
            }
            entities.SetSkin(key, std::move(skin), false);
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
            if (state != State::InGame || runtimeId == 0)
                return;
            const bool self = p.runtimeEntityId == runtimeId;
            entity::Entity actor;
            if (!self && !entities.Find(p.runtimeEntityId, actor))
                return;
            switch (p.actionId) {
            case AnimatePacketActionId::SwingArm:
                if (!self && !actor.isItem && p.hand != 1)
                    entities.Swing(p.runtimeEntityId);
                break;
            case AnimatePacketActionId::WakeUp:
                if (self) {
                    std::lock_guard lock(attrMutex);
                    ownFlagWords[1] &= ~proto::FlagsMetadataFlags2::Sleeping;
                    ownPlayerFlags &= ~INT64_C(2);
                } else if (actor.isPlayer) {
                    entities.SetSleeping(p.runtimeEntityId, false);
                    entities.SetSleeping(p.runtimeEntityId, false, true);
                }
                break;
            case AnimatePacketActionId::CriticalHit:
            case AnimatePacketActionId::MagicCriticalHit: {
                ParticleEvent pe;
                pe.name = p.actionId == AnimatePacketActionId::CriticalHit ? "minecraft:critical_hit_emitter"
                                                                           : "minecraft:magic_critical_hit_emitter";
                pe.x = self ? pose.x : actor.pos.x;
                pe.y = (self ? pose.y : actor.pos.y) + 1.0;
                pe.z = self ? pose.z : actor.pos.z;
                const double count = p.data;
                if (count >= std::numeric_limits<int32_t>::min() && count <= std::numeric_limits<int32_t>::max()) {
                    pe.molang = "{\"variable.particle_count\":" + std::to_string(static_cast<int32_t>(count)) + "}";
                }
                PushParticle(std::move(pe));
                break;
            }
            default:
                break;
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
            if (state != State::InGame)
                return;
            if (runtimeId == 0 || p.runtimeEntityId != runtimeId) {
                entity::Entity actor;
                if (!entities.Find(p.runtimeEntityId, actor) || actor.isItem)
                    return;
                for (const PlayerAttributesEntry& a : p.attributes) {
                    const float value = ClampedAttributeValue(a);
                    entities.SetAttribute(p.runtimeEntityId, a.name, std::fmin(a.min, a.max), value, a.max);
                    if (a.name == "minecraft:health")
                        entities.SetHealth(p.runtimeEntityId, value);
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
                        ownAttributes[a.name] = ClampedAttributeValue(a);
                }
            }
            for (const PlayerAttributesEntry& a : p.attributes) {
                if (a.name == "minecraft:health") {
                    const float health = ClampedAttributeValue(a);
                    const bool recent =
                        std::chrono::steady_clock::now() - lastHurtAt < std::chrono::milliseconds(250);
                    if (lastHealth >= 0.0f && health < lastHealth - 0.01f && health > 0.0f && !recent)
                        NoteHurt();
                    lastHealth = health;
                    std::lock_guard<std::mutex> lk(deathMutex);
                    if (health > 0.0f && deathPending) {
                        deathPending = false;
                        deathCause.clear();
                    } else if (health <= 0.0f) {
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
            ApplyEntityLink(p.link);
        });
    }

    void BedrockSession::ApplyEntityLink(const proto::Link& link) {
        const int64_t rider = link.riderEntityId == 0 ? static_cast<int64_t>(uniqueId) : link.riderEntityId;
        const int64_t vehicle = link.type == 0 ? 0 : link.riddenEntityId;
        entities.SetVehicle(rider, vehicle);
        if (rider == static_cast<int64_t>(uniqueId)) {
            ridingUid = vehicle;
            ridingDriver = link.type == 1;
        }
        Log("bedrock", "link rider={} vehicle={} type={}", rider, link.riddenEntityId, int(link.type));
    }
}
