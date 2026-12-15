#include "client/systems/attachable/BedrockHandAnimation.hpp"
#include "client/systems/attachable/Geometry.hpp"
#include "client/systems/model/EntityTracker.hpp"
#include "world/movement/PerlinSineTable.hpp"
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>
#include <numbers>

namespace perlin::entity::bedrock {
    namespace {
        constexpr float pi = std::numbers::pi_v<float>;
    }
    float WalkStep(float horizontal, bool onGround, bool sneaking) {
        return onGround && !sneaking && horizontal <= 8.0f ? horizontal : 0.0f;
    }

    float CameraBobAmount(float previous, float horizontal, bool walking) {
        const float target = walking ? std::min(horizontal, 0.1f) : 0.0f;
        return previous + (target - previous) * 0.08f;
    }

    glm::mat4 CameraBob(float distance, float amount, float pitch) {
        using physics::bds::CurrentSineEntry;
        using physics::bds::SineIndex;
        const float cycle = std::abs(distance) < 32768.0f ? distance : std::fmod(distance, 2.0f);
        const float phase = -cycle * pi * 10430.378f;
        const float sine = CurrentSineEntry(SineIndex(phase));
        const float cosine = CurrentSineEntry(SineIndex(phase + 16384.0f));
        const float roll = glm::radians(amount * sine * 3.0f * 0.6f);
        const glm::mat4 bank = glm::rotate(glm::mat4(1), roll, glm::vec3(0, 0, 1));
        const glm::vec4 step(amount * sine * 0.65f * 0.6f * 0.6f, amount * std::abs(cosine) * 1.75f * 0.6f, 0,
                             0);
        // The camera offset is yaw-aligned. Undo the bank for the offset, then project it into the pitched view.
        const glm::vec4 level = glm::transpose(bank) * step;
        const float tilt = glm::radians(pitch);
        return glm::translate(bank, glm::vec3(level.x, level.y * std::cos(tilt), -level.y * std::sin(tilt)));
    }

    attachable::BoneXform FirstPersonArm(float attack, float equip) {
        const float t = std::clamp(attack, 0.0f, 1.0f);
        const float envelope = t == 1 ? 0 : std::sin(pi * t);
        const float pull = envelope * (1 - t) * (1 - t);
        const float push = envelope * t;
        const float across = std::sin(glm::radians(112 * push));
        attachable::BoneXform arm;
        arm.position = {13.5f - across * std::min(7.0f, 15.5f * across),
                        -10 - 10 * equip + 7.5f * std::sin(glm::radians(200 * pull)) - 15 * push,
                        12 + 1.75f * std::sin(glm::radians(120 * push))};
        arm.rotation = glm::vec3(95, -45, 115) + glm::vec3(-60, 40, 20) * std::sin(glm::radians(280 * pull));
        return arm;
    }

    glm::mat4 ArmTransform(float attack, float equip, bool left, bool slim) {
        const auto arm = FirstPersonArm(attack, equip);
        // Hand meshes are in pixels relative to the shoulder with Y down.
        const float side = left ? -1.0f : 1.0f;
        const glm::mat4 view = glm::scale(glm::mat4(1), glm::vec3(side, 1, -1) / 16.0f);
        const glm::vec3 shoulder(-5, (slim ? 21.5f : 22.0f) - static_cast<float>(kPlayerEye) * 16, 0);
        return glm::translate(view, arm.position + shoulder) * attachable::EulerZYX(arm.rotation) *
               glm::scale(glm::mat4(1), glm::vec3(side, -1, 1));
    }

    glm::mat4 ItemTransform(float attack, float equip, bool left) {
        // Item models supply their own resting grip. Apply the change at the wrist
        // so rotating the arm also carries the item around the shoulder.
        static const glm::mat4 rest = ArmTransform(0, 0, false, false);
        static const glm::mat3 inverseRest = glm::inverse(glm::mat3(rest));
        const glm::mat4 arm = ArmTransform(attack, equip, false, false);
        const glm::vec4 wrist(0, 7, 0, 1);
        const glm::vec3 grip = glm::vec3(0.56f, -0.52f, -0.72f) + glm::vec3((arm - rest) * wrist);
        const glm::mat3 turn = glm::mat3(arm) * inverseRest;
        const glm::mat4 item = glm::translate(glm::mat4(1), grip) * glm::mat4(turn);
        if (!left)
            return item;
        const glm::mat4 mirror = glm::scale(glm::mat4(1), glm::vec3(-1, 1, 1));
        return mirror * item * mirror;
    }

    int CrossbowChargeTicks(int quickCharge) {
        return std::max(1, 25 - 5 * std::clamp(quickCharge, 0, 5));
    }

    int CrossbowFrame(const CrossbowState& state, float usedTicks) {
        switch (state.projectile) {
        case CrossbowState::Projectile::Arrow:
            return 4;
        case CrossbowState::Projectile::Rocket:
            return 5;
        case CrossbowState::Projectile::None:
            break;
        }
        if (!(usedTicks >= 0.0f))
            return -1;
        const float duration = static_cast<float>(CrossbowChargeTicks(state.quickCharge));
        const float pull = std::min(std::floor(usedTicks), duration) / duration;
        const float eased = (pull * pull + 2.0f * pull) / 3.0f;
        return static_cast<int>(eased * 0.99f * 5.0f);
    }

    glm::vec3 HandBob(float distance, float amount) {
        const float phase = pi * distance;
        return glm::vec3(-9.75f * std::sin(phase), -15 * std::abs(std::cos(phase)), 0) * (amount / 16);
    }
}
