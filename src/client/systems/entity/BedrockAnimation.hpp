#pragma once

#include "client/systems/attachable/BedrockHandAnimation.hpp"
#include "client/systems/entity/EntityQuery.hpp"
#include <array>

namespace perlin::entity::bedrock {
    bool UsePlayerPose(bool standardRig, bool firstPerson, bool bedrockAnimations);
    float CapeFlapAmount(glm::vec3 lag, float bodyYaw);
    struct SwimBlend {
        void Tick(const Entity& entity);
        float Sample(float partialTick) const;

    private:
        float previous = 0;
        float current = 0;
    };

    void HoldCrossbow(attachable::Pose& pose, const QueryContext& c, bool leftHanded);
    attachable::Pose PlayerPose(const QueryContext& context, float attack, bool leftHanded, bool eating,
                                bool offhandSwing = false,
                                std::array<SpearAttachmentMotion, 2>* spearMotion = nullptr);
}
