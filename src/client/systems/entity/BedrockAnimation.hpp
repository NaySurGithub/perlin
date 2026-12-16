#pragma once

#include "client/systems/attachable/BedrockHandAnimation.hpp"
#include "client/systems/entity/EntityQuery.hpp"
#include <array>
#include <vector>

namespace perlin::attachable {
    struct Quad;
}

namespace perlin::entity::bedrock {
    bool UsePlayerPose(bool standardRig, bool firstPerson, bool bedrockAnimations);
    float CapeFlapAmount(glm::vec3 lag, float bodyYaw);
    glm::mat4 RiptideTransform(float pitch, double lifeTicks);
    std::vector<attachable::Quad> RiptideEffect(double lifeTicks);
    void HoldCrossbow(attachable::Pose& pose, const QueryContext& c, bool leftHanded);
    attachable::Pose PlayerPose(const QueryContext& context, float attack, bool leftHanded, bool eating,
                                bool offhandSwing = false,
                                std::array<SpearAttachmentMotion, 2>* spearMotion = nullptr);
}
