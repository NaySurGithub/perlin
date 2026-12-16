#pragma once

#include "client/systems/attachable/BedrockHandAnimation.hpp"
#include "client/systems/entity/EntityQuery.hpp"
#include <array>

namespace perlin {
    struct CameraPose;
}

namespace perlin::entity::bedrock {
    bool UsePlayerPose(bool standardRig, bool firstPerson, bool bedrockAnimations);
    molang::Scope PlayerRenderScope(const QueryContext& context, float attackTime, bool paperDoll);
    float CapeFlapAmount(glm::vec3 lag, float bodyYaw);
    glm::dvec3 SleepingAnchor(glm::ivec3 bedHead, bool strawBed);
    CameraPose SleepingCamera(glm::ivec3 bedHead, int direction, bool strawBed, float seconds);
    float SleepingFade(float seconds);
    void HoldCrossbow(attachable::Pose& pose, const QueryContext& c, bool leftHanded);
    attachable::Pose PlayerPose(const QueryContext& context, float attack, bool leftHanded, bool eating,
                                bool offhandSwing = false,
                                std::array<SpearAttachmentMotion, 2>* spearMotion = nullptr);

    struct WalkSample {
        float distance = 0;
        float speed = 0;
    };

    float PlayerBodyYaw(float body, float facing, glm::vec2 movement, bool swinging);

    class WalkCycle {
    public:
        void Reset(uint32_t lastJump);
        void Tick(const Entity& entity, float horizontal, float bodyTurn, bool hurt);
        WalkSample Sample(float partialTick) const;

    private:
        float distance = 0;
        float speed = 0;
        float previousSpeed = 0;
        uint32_t jumpSerial = 0;
        int jumpWait = 0;
        bool jumping = false;
    };
}
