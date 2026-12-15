#pragma once

#include "client/systems/attachable/BedrockHandAnimation.hpp"
#include "client/systems/entity/EntityQuery.hpp"

namespace perlin::entity::bedrock {
    bool UsePlayerPose(bool standardRig, bool firstPerson, bool bedrockAnimations);
    void HoldCrossbow(attachable::Pose& pose, const QueryContext& c, bool leftHanded);
    attachable::Pose PlayerPose(const QueryContext& context, float attack, bool leftHanded, bool eating,
                                bool offhandSwing = false, SpearAttachmentMotion* spearMotion = nullptr);
}
