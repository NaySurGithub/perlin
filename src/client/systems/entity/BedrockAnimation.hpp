#pragma once

#include "client/systems/attachable/BedrockHandAnimation.hpp"
#include "client/systems/entity/EntityQuery.hpp"
#include <array>

namespace perlin {
    struct CameraPose;
}

namespace perlin::entity::bedrock {
    bool UsePlayerPose(bool standardRig, bool firstPerson, bool bedrockAnimations);
    float CapeFlapAmount(glm::vec3 lag, float bodyYaw);
    glm::dvec3 SleepingAnchor(glm::ivec3 bedHead, bool strawBed);
    CameraPose SleepingCamera(glm::ivec3 bedHead, int direction, bool strawBed, float seconds);
    float SleepingFade(float seconds);
    void HoldCrossbow(attachable::Pose& pose, const QueryContext& c, bool leftHanded);
    attachable::Pose PlayerPose(const QueryContext& context, float attack, bool leftHanded, bool eating,
                                bool offhandSwing = false,
                                std::array<SpearAttachmentMotion, 2>* spearMotion = nullptr);
}
