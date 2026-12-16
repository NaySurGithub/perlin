#include "client/systems/entity/BedrockAnimation.hpp"
#include "client/systems/attachable/AnimationStyle.hpp"
#include "client/systems/attachable/Geometry.hpp"
#include "util/Angles.hpp"
#include "world/movement/PerlinSineTable.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace perlin::entity::bedrock {
    namespace {
        constexpr float pi = std::numbers::pi_v<float>;

        void Swim(attachable::Pose& pose, const QueryContext& c) {
            const bool crawl = c.e->crawling;
            const float amount = c.swimAmount;
            const float pitch = crawl ? 0.0f : c.pitch;
            auto& root = pose["root"];
            root.rotation.x = amount * (90.0f + pitch);
            root.position = amount * glm::vec3(0, 5 + 17 * std::sin(glm::radians(pitch)),
                                               17 * std::cos(glm::radians(pitch)));
            auto& head = pose["head"].rotation;
            head.x = std::lerp(c.pitch, -45.0f, amount);

            // Crawling follows distance, so stopping mid-stride holds the arms in place.
            const float phase = std::fmod(crawl ? c.limbSwing / 15.0f : c.swimTime, 1.3f);
            const float reach = std::clamp((phase - 0.7f) / 0.4f, 0.0f, 1.0f);
            const float recover = std::max(0.0f, (phase - 1.1f) / 0.2f);
            const float sweep = 107.2f * std::min(phase / 0.7f, 1.0f - reach);
            const float kick = 17.2f * std::cos(glm::radians(crawl ? 30 * c.limbSwing : 390 * c.life));
            for (const bool left : {false, true}) {
                const float side = left ? -1.0f : 1.0f;
                auto& leg = pose[left ? "leftleg" : "rightleg"].rotation;
                leg.x = std::lerp(leg.x, side * kick, amount);
                auto& arm = pose[left ? "leftarm" : "rightarm"].rotation;
                // Fold the half-turns on Y and Z into X so the transition
                // does not twist the forearm about its length.
                arm = glm::mix(arm, glm::vec3(-180 + 90 * (reach - recover), 0, -side * sweep), amount);
            }
        }

        void UseItem(attachable::Pose& pose, const QueryContext& c, bool left, bool eating, float yaw) {
            const auto& e = *c.e;
            const std::string& item = c.useOffhand ? e.offHand : e.mainHand;
            auto& arm = pose[left ? "leftarm" : "rightarm"];
            auto& other = pose[left ? "rightarm" : "leftarm"];
            const float side = left ? -1.0f : 1.0f;
            const float crouch = e.Has(flag::Sneaking) ? 15.0f : 0.0f;
            if (item == "minecraft:bow") {
                if (c.usedTicks <= 0 || c.usedTicks >= c.maxUseTicks)
                    return;
                arm.rotation.x = other.rotation.x = c.pitch - 90 - crouch;
                arm.rotation.y += yaw - side * 5;
                other.rotation.y += yaw + side * 27.5f;
                pose[left ? "leftitem" : "rightitem"].rotation.y -= side * 10;
            } else if (item == "minecraft:crossbow") {
                const auto& state = c.useOffhand ? e.offHandCrossbow : e.mainHandCrossbow;
                if (state.projectile != CrossbowState::Projectile::None)
                    return;
                const float draw = std::clamp(
                    c.usedTicks / static_cast<float>(CrossbowChargeTicks(state.quickCharge)), 0.0f, 1.0f);
                arm.rotation = {-60, -45 * side, -2.5f * side};
                other.position.z = 0.5f;
                other.rotation = {-65 - 5 * draw, side * 30 * draw, side * (20 + 10 * draw)};
            } else if (item == "minecraft:trident") {
                const float charge = std::clamp(c.usedTicks / 10.0f, 0.0f, 1.0f);
                const float idle = 2.865f * (1 + std::cos(glm::radians(c.life * 103.2f)));
                arm.rotation = {0.5f * arm.rotation.x - 143.5f - 22.5f * charge, 0,
                                arm.rotation.z - side * idle};
            } else if (item == "minecraft:spyglass") {
                arm.rotation = {std::clamp(c.pitch - 105 - crouch, -170.0f, 180.0f),
                                side * std::clamp(side * yaw - 15, -60.0f, 90.0f), side * 5};
            } else if (item == "minecraft:goat_horn" || item == "minecraft:brush") {
                const bool horn = item == "minecraft:goat_horn";
                arm.rotation = {std::clamp(c.pitch, -43.0f, 14.0f) - (horn ? 75 : 50),
                                side * (std::clamp(side * yaw, -37.0f, 43.0f) - (horn ? 30 : 0)), side * 5};
                if (horn && !e.javaEdition) {
                    auto& grip = pose[left ? "leftitem" : "rightitem"];
                    grip.rotation = {15, 0, side * 100};
                    grip.position = {side * 4, 0, 1};
                }
            } else if (eating) {
                const float lift = std::clamp(c.usedTicks / 4.0f, 0.0f, 1.0f);
                const float bite = 11.25f * std::abs(std::sin(c.usedTicks * pi / 4));
                arm.rotation += lift * glm::vec3(bite - 60, side * (bite - 22.5f), side * (bite - 5.625f));
            }
        }
    }

    bool UsePlayerPose(bool standardRig, bool firstPerson, bool bedrockAnimations) {
        return (bedrockAnimations || standardRig) &&
               !(firstPerson ? anim::ClassicFirstPerson(bedrockAnimations)
                             : anim::ClassicThirdPerson(bedrockAnimations));
    }

    molang::Scope PlayerRenderScope(const QueryContext& c, float attackTime, bool paperDoll) {
        using molang::Value;
        molang::Scope scope;
        auto& vars = scope.variables;
        const Entity& player = *c.e;
        const auto empty = [](std::string_view item) {
            return item.empty() || item == "minecraft:air";
        };
        const auto mapOrPhoto = [](std::string_view item) {
            return item == "minecraft:filled_map" || item == "minecraft:photo_item";
        };
        const bool mainMap = mapOrPhoto(player.mainHand);
        vars["is_first_person"] = Value::Num(c.firstPerson);
        vars["is_paperdoll"] = Value::Num(paperDoll);
        vars["attack_time"] = Value::Num(attackTime);
        vars["player_x_rotation"] = Value::Num(c.pitch);
        vars["swim_amount"] = Value::Num(c.swimAmount);
        vars["helmet_layer_visible"] = Value::Num(empty(player.armor[0]));
        vars["chest_layer_visible"] = Value::Num(1);
        vars["leg_layer_visible"] = Value::Num(1);
        vars["boot_layer_visible"] = Value::Num(1);
        vars["mainhand_map_or_photo"] = Value::Num(mainMap);
        vars["offhand_map_or_photo"] = Value::Num(mapOrPhoto(player.offHand));
        vars["two_handed_map"] = Value::Num(mainMap && empty(player.offHand));
        const float remaining = c.using_ && !c.useOffhand && c.maxUseTicks > 0
                                    ? 1 - std::clamp(c.usedTicks / c.maxUseTicks, 0.0f, 1.0f)
                                    : 0.0f;
        vars["item_use_normalized"] = Value::Num(remaining);
        return scope;
    }

    float CapeFlapAmount(glm::vec3 lag, float bodyYaw) {
        const float vertical = std::clamp((lag.y * 40.0f + 6.0f) / 126.0f, 0.0f, 1.0f);
        const float distance = glm::length(glm::vec2(lag.x, lag.z));
        if (distance < 0.0001f)
            return vertical;

        using physics::bds::CurrentSineEntry;
        using physics::bds::SineIndex;
        const float phase = (-glm::radians(bodyYaw) - pi) * 10430.378f;
        const glm::vec2 behind(CurrentSineEntry(SineIndex(phase)),
                               CurrentSineEntry(SineIndex(phase + 16384.0f)));
        const float alignment = std::clamp(glm::dot(glm::vec2(lag.x, lag.z) / distance, behind), 0.0f, 1.0f);
        const float horizontal = std::min((std::abs(lag.x) + std::abs(lag.z)) * alignment * 50.0f, 90.0f);
        return std::min(vertical + horizontal / 126.0f, 1.0f);
    }

    FlightRotation GlidingRotation(float seconds, float pitch, float yaw, glm::vec2 velocity) {
        const float ticks = seconds * 20.0f;
        FlightRotation rotation{(-90.0f - pitch) * std::clamp(ticks * ticks / 100.0f, 0.0f, 1.0f)};

        using physics::bds::CurrentSineEntry;
        using physics::bds::SineIndex;
        const float azimuth = (-glm::radians(yaw) - pi) * 10430.378f;
        const float elevation = -glm::radians(pitch) * 10430.378f;
        const glm::vec2 look =
            -CurrentSineEntry(SineIndex(elevation + 16384.0f)) *
            glm::vec2(CurrentSineEntry(SineIndex(azimuth)), CurrentSineEntry(SineIndex(azimuth + 16384.0f)));
        const float cross = look.y * velocity.x - look.x * velocity.y;
        if (std::abs(cross) >= 0.0625f) {
            // Bedrock retains the horizontal component's length when looking up or down.
            const float dot = glm::dot(look, velocity) / glm::length(velocity);
            rotation.bank = std::copysign(glm::degrees(std::acos(std::clamp(dot, -1.0f, 1.0f))), cross);
        }
        return rotation;
    }

    attachable::BoneXform ElytraWingPose(ElytraMode mode, glm::vec2 speed, float swimAmount) {
        const glm::vec3 scale(1, 1, 2);
        switch (mode) {
        case ElytraMode::Gliding: {
            const float length = glm::length(speed);
            const float ratio =
                speed.y < 0 && length > 1e-4f ? 1 - std::pow(std::min(1.0f, -speed.y / length), 1.5f) : 1.0f;
            return {{2, 2, -2}, {15 + 5 * ratio, 0, -15 - 75 * ratio}, scale};
        }
        case ElytraMode::Sneaking:
            return {{2, 3, -2}, {20, -15, -45}, scale};
        case ElytraMode::Sleeping:
            return {{5, 4, -2}, {0, 0, -15}, scale};
        case ElytraMode::Swimming:
            return {{5, 2, -2}, {15 * swimAmount, 0, -15}, scale};
        default:
            return {{4.5f, 4, -2}, {15, 0, -13}, scale};
        }
    }

    attachable::BoneXform ElytraAnimation::Sample(const QueryContext& c, glm::vec2 speed) {
        using enum ElytraMode;
        static constexpr ElytraMode transitions[][4] = {
            {Gliding, Sneaking, Sleeping, Swimming}, {Sleeping, Swimming, Gliding, Resting},
            {Gliding, Sleeping, Swimming, Sneaking}, {Gliding, Sneaking, Swimming, Sleeping},
            {Gliding, Sneaking, Sleeping, Swimming},
        };
        if (c.now < sampled)
            *this = {};
        if (sampled < 0.0)
            outgoing = wing = ElytraWingPose(Resting, {}, 0);
        const bool active[] = {true, c.e->Has(flag::Gliding), c.e->Has(flag::Sneaking), c.e->sleeping,
                               c.e->Has(flag::Swimming)};
        if (c.now != sampled) {
            ElytraMode next = Resting;
            for (const ElytraMode candidate : transitions[static_cast<size_t>(mode)])
                if (active[static_cast<size_t>(candidate)]) {
                    next = candidate;
                    break;
                }
            if (next != mode) {
                outgoing = wing;
                mode = next;
                changed = c.now;
            }
            sampled = c.now;
        }
        wing = ElytraWingPose(mode, speed, c.swimAmount);
        const float blend = std::clamp(static_cast<float>((c.now - changed) / 0.1), 0.0f, 1.0f);
        wing.position = glm::mix(outgoing.position, wing.position, blend);
        wing.rotation = glm::mix(outgoing.rotation, wing.rotation, blend);
        return wing;
    }

    void HoldCrossbow(attachable::Pose& pose, const QueryContext& c, bool leftHanded) {
        const auto& e = *c.e;
        const bool mainLoaded = e.mainHand == "minecraft:crossbow" &&
                                e.mainHandCrossbow.projectile != CrossbowState::Projectile::None;
        const bool offLoaded = e.offHand == "minecraft:crossbow" &&
                               e.offHandCrossbow.projectile != CrossbowState::Projectile::None;
        const bool offhand = c.using_ ? c.useOffhand : !mainLoaded;
        if (!(offhand ? offLoaded : mainLoaded))
            return;

        const bool left = leftHanded != offhand;
        const float side = left ? -1.0f : 1.0f;
        const float yaw = side * math::WrapDegrees(c.headYaw - c.bodyYaw);
        const bool sneaking = e.Has(flag::Sneaking);
        auto& lead = pose[left ? "leftarm" : "rightarm"].rotation;
        auto& support = pose[left ? "rightarm" : "leftarm"].rotation;
        if (!e.Has(flag::Swimming)) {
            lead.x = support.x = c.pitch - 93 - (sneaking ? 27 : 0);
            lead.y = side * std::clamp(yaw, -60.0f, 45.0f);
            support.y = side * (42 + std::clamp(yaw, -45.0f, 5.0f));
        }
        if (sneaking)
            support.z -= 15 * side;
    }

    attachable::Pose PlayerPose(const QueryContext& c, float attack, bool leftHanded, bool eating,
                                bool offhandSwing, std::array<SpearAttachmentMotion, 2>* spearMotion) {
        const auto& e = *c.e;
        const auto* mainSpear = spearMotion ? perlin::bedrock::FindSpear(e.mainHand) : nullptr;
        const auto* offSpear = spearMotion ? perlin::bedrock::FindSpear(e.offHand) : nullptr;
        const bool attackLeft = leftHanded != offhandSwing;
        attachable::Pose pose;
        const float yaw = math::WrapDegrees(c.headYaw - c.bodyYaw);
        const bool riding = e.Has(flag::Riding);
        const bool crouch = e.Has(flag::Sneaking) && !riding && !e.sleeping;
        const float moveSpeed =
            std::min(c.limbAmount, 1.0f) * (!e.javaEdition && e.Has(flag::Baby) ? 1.5f : 1.0f);
        const float stride = std::cos(glm::radians(38.17f * c.limbSwing)) * moveSpeed * 57.3f;
        const bool tooting =
            !e.javaEdition && c.using_ && (c.useOffhand ? e.offHand : e.mainHand) == "minecraft:goat_horn";
        const float idle = tooting ? 0.0f : 2.865f * (1 + std::cos(glm::radians(c.life * 103.2f)));
        pose["head"].rotation = {e.Has(flag::Gliding) ? -45.0f : c.pitch, yaw, 0};
        for (const bool left : {false, true}) {
            const float side = left ? -1.0f : 1.0f;
            const bool main = left == leftHanded;
            const auto& item = main ? e.mainHand : e.offHand;
            auto& arm = pose[left ? "leftarm" : "rightarm"].rotation;
            auto& leg = pose[left ? "leftleg" : "rightleg"].rotation;
            leg = riding ? glm::vec3(-81, side * 18, 0) : side * glm::vec3(stride * 1.4f, 0.1f, 0.1f);
            arm = {-side * stride - (riding ? 36 : 0), 0, side * idle};
            if (!item.empty() && item != "minecraft:air")
                arm.x = arm.x * 0.5f - 18;
            if (crouch) {
                arm.x -= 5.7f;
                leg.x -= 28;
            }
            const bool shieldRaised =
                e.javaEdition ? item == "minecraft:shield" && (c.blocking || (!c.offhandParity && crouch)) &&
                                    (!c.offhandParity || !e.isSelf || main != c.useOffhand)
                              : c.blocking && ShieldBlocksInHand(e.mainHand, e.offHand, main,
                                                                 c.offhandParity && !c.useOffhand);
            if (shieldRaised) {
                arm += glm::vec3(-20, side * (main ? -30 : -20), -side * (main ? 25 : 20));
                if (!e.javaEdition) {
                    auto& grip = pose[left ? "leftitem" : "rightitem"];
                    const bool loaded = !main && e.mainHand == "minecraft:crossbow" &&
                                        e.mainHandCrossbow.projectile != CrossbowState::Projectile::None;
                    grip.position = {-side * (loaded ? 2.5f : 1.0f), loaded ? -2.0f : -3.0f, 0};
                    grip.rotation = {loaded ? 30.0f : 0.0f,
                                     -side * (main     ? 60
                                              : loaded ? 10
                                                       : 70),
                                     -side * (main     ? 45
                                              : loaded ? 50
                                                       : 65)};
                }
            }
        }
        if (crouch) {
            pose["root"].position = {0, 1.25f, 9};
            pose["root"].rotation.x = 28;
            pose["body"].position.y = -2;
            pose["head"].position.y = -1;
            pose["head"].rotation.x -= 28;
        }
        if (c.swimAmount > 0)
            Swim(pose, c);
        if (e.sleeping)
            pose["head"].rotation = {30, 0, 0};
        if (attack > 0 && attack < 1 && !(offhandSwing ? offSpear : mainSpear)) {
            const float side = attackLeft ? -1.0f : 1.0f;
            const float remaining = 1 - attack;
            const float square = remaining * remaining;
            const float windup = std::sin(pi * square * square);
            const float strike = std::sin(pi * attack) + 1.2f * windup;
            const float twist = e.javaEdition ? 5.0f : 10.0f;
            pose["body"].rotation.y = side * twist * std::sin(2 * pi * std::sqrt(attack));
            auto& lead = pose[attackLeft ? "leftarm" : "rightarm"].rotation;
            lead.x -= 30 * strike;
            lead.y += side * (90 * windup - 30);
            pose[attackLeft ? "rightarm" : "leftarm"].rotation.x -= 10 * strike;
        }
        for (const bool left : {false, true}) {
            const bool main = left == leftHanded;
            const auto* spear = main ? mainSpear : offSpear;
            if (!spear)
                continue;
            const float side = left ? -1.0f : 1.0f;
            const bool usingSpear = c.using_ && main != c.useOffhand;
            const float jab = left == attackLeft ? attack : 0.0f;
            const auto motion = SampleSpear(*spear, jab, usingSpear ? c.usedTicks : -1.0f);
            const bool horizontal = e.crawling || c.swimAmount > 0 || e.Has(flag::Gliding);
            const float aim = horizontal ? -115 + (e.crawling ? c.pitch : 0) : c.pitch - 30;
            const float twist =
                !usingSpear && jab > 0 && jab < 1 ? side * 10 * std::sin(2 * pi * std::sqrt(jab)) : 0.0f;
            pose["body"].rotation.y += twist;
            auto& arm = pose[left ? "leftarm" : "rightarm"].rotation;
            arm.x = aim - (crouch ? 27 : 0) + motion.armRotation.x;
            arm.y = side * (std::clamp(side * yaw, -60.0f, 45.0f) + motion.armRotation.y) - twist;
            arm.z += side * motion.armRotation.z;
            auto& grip = pose[left ? "leftitem" : "rightitem"];
            grip.position = {0, -1.5f, -1.5f};
            grip.rotation.x = motion.thirdPitch;
            (*spearMotion)[left] = {grip, kSpearMotionScale * motion.thirdReach, side * motion.thirdRoll};
        }
        if (c.using_)
            UseItem(pose, c, leftHanded != c.useOffhand, eating, yaw);
        return pose;
    }

    float PlayerBodyYaw(float body, float facing, glm::vec2 movement, bool swinging) {
        float target = body;
        if (swinging)
            target = facing;
        else if (glm::length(movement) > 0.05f)
            target = glm::degrees(std::atan2(movement.y, movement.x)) - 90.0f;
        body += 0.3f * math::WrapDegrees(target - body);
        const float gap = std::clamp(math::WrapDegrees(facing - body), -75.0f, 75.0f);
        const float excess = std::max(std::abs(gap) - 50.0f, 0.0f);
        return math::WrapDegrees(facing - gap + std::copysign(excess * 0.75f, gap));
    }

    void WalkCycle::Reset(uint32_t lastJump) {
        *this = {};
        jumpSerial = lastJump;
    }

    void WalkCycle::Tick(const Entity& e, float horizontal, float bodyTurn, bool hurt) {
        if (e.Has(flag::Riding) || e.vehicleUid != 0) {
            previousSpeed = speed = 0;
            jumpSerial = e.jumpSerial;
            jumpWait = 0;
            jumping = false;
            return;
        }
        if (e.jumpSerial != jumpSerial) {
            jumpSerial = e.jumpSerial;
            // A server can send the jump event before the position leaves the ground.
            jumpWait = 5;
        }
        if (e.onGround) {
            jumping = false;
            jumpWait = std::max(0, jumpWait - 1);
        } else if (jumpWait > 0) {
            jumping = true;
            jumpWait = 0;
        }
        const float input =
            horizontal > 0 ? std::min(0.4f, horizontal * 1.6f) : std::min(0.2f, std::abs(bodyTurn) * 0.02f);
        const float modifier = (hurt || e.Has(flag::Onfire) ? 1.5f : 1.0f) * (jumping ? 0.35f : 1.0f);
        previousSpeed = speed;
        speed = speed * 0.6f + modifier * input;
        distance += speed;
    }

    WalkSample WalkCycle::Sample(float partialTick) const {
        return {distance - speed * (1.0f - partialTick), std::lerp(previousSpeed, speed, partialTick)};
    }

}
