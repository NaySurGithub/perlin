#pragma once

#include "client/systems/attachable/BedrockHandAnimation.hpp"
#include "client/systems/entity/EntityQuery.hpp"
#include <array>

namespace perlin::entity::bedrock {
    bool UsePlayerPose(bool standardRig, bool firstPerson, bool bedrockAnimations);
    float CapeFlapAmount(glm::vec3 lag, float bodyYaw);
    struct FlightRotation {
        float pitch = 0;
        float bank = 0;
    };
    FlightRotation GlidingRotation(float seconds, float pitch, float yaw, glm::vec2 velocity);

    enum class ElytraMode { Resting, Gliding, Sneaking, Sleeping, Swimming };
    attachable::BoneXform ElytraWingPose(ElytraMode mode, glm::vec2 speed, float swimAmount);

    struct ElytraAnimation {
        attachable::BoneXform Sample(const QueryContext& context, glm::vec2 speed);

    private:
        ElytraMode mode = ElytraMode::Resting;
        attachable::BoneXform wing, outgoing;
        double changed = 0;
        double sampled = -1;
    };

    void HoldCrossbow(attachable::Pose& pose, const QueryContext& c, bool leftHanded);
    attachable::Pose PlayerPose(const QueryContext& context, float attack, bool leftHanded, bool eating,
                                bool offhandSwing = false,
                                std::array<SpearAttachmentMotion, 2>* spearMotion = nullptr);
}
