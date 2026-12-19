#pragma once

#include "client/systems/gfx/RenderContext.hpp"
#include "client/systems/gfx/SkinVertex.hpp"
#include <glm/gtc/matrix_transform.hpp>
#include <array>
#include <cstring>

namespace scene_test {
    // Fixed geometry removes resource-pack and network dependencies from
    // the offscreen test. Exercise Perlin's actual skinning and draw queues.
    class Crowd {
        std::array<perlin::SkinVertex, 144> vertices{};
        uint32_t skin = 0;
        bool initialized = false;

    public:
        size_t compute = 0, cpu = 0;
        Crowd() {
            size_t write = 0;
            const auto part = [&](uint32_t bone, glm::vec3 lower, glm::vec3 size) {
                for (int axis = 0; axis < 3; ++axis) {
                    for (int side = 0; side < 2; ++side) {
                        glm::vec3 n(0);
                        n[axis] = side ? 1.f : -1.f;
                        for (int i = 0; i < 4; ++i) {
                            glm::vec3 p(0);
                            p[axis] = float(side);
                            const float u = i == 1 || i == 2 ? 1.f : 0.f, v = i >= 2 ? 1.f : 0.f;
                            p[(axis + 1) % 3] = side ? u : v;
                            p[(axis + 2) % 3] = side ? v : u;
                            p = lower + p * size;
                            vertices[write++] = {p.x, p.y, p.z, u, v, n.x, n.y, n.z, bone};
                        }
                    }
                }
            };
            part(0, {-.25f, .7f, -.14f}, {.5f, .7f, .28f});
            part(1, {-.24f, 1.4f, -.24f}, {.48f, .48f, .48f});
            for (unsigned i = 0; i < 2; ++i) {
                part(2 + i, {i ? .25f : -.45f, -.7f, -.11f}, {.2f, .7f, .22f});
                part(4 + i, {i ? .01f : -.24f, -.7f, -.12f}, {.23f, .7f, .24f});
            }
        }
        bool Submit(perlin::RenderContext& ctx, int index, int count, float time, uint32_t texture) {
            using namespace perlin;
            if (!initialized) {
                skin = ctx.UiCreateSkin(vertices.data(), vertices.size());
                initialized = true;
            }
            const float angle = .7f * std::sin(time * 6 + float(index) * .213f);
            const glm::mat4 identity(1);
            glm::mat4 bones[6] = {identity, identity, identity, identity, identity, identity};
            for (int i = 2; i < 6; ++i) {
                const auto root = glm::translate(identity, glm::vec3(0, i < 4 ? 1.4f : .7f, 0));
                bones[i] = glm::rotate(root, (i == 2 || i == 5) ? angle : -angle, glm::vec3(1, 0, 0));
            }
            UiDraw draw;
            draw.material = DrawMaterial::Entity;
            draw.depth = true;
            draw.texture = texture;
            draw.premultiplied = false;
            if (skin) {
                SkinDraw pose;
                pose.bones = &bones[0][0][0];
                pose.boneCount = 6;
                pose.bounds[1] = .95f;
                pose.bounds[3] = 1.4f;
                draw.mesh = ctx.UiCreateSkinnedFrameMesh(skin, pose);
            }
            if (draw.mesh)
                ++compute;
            else {
                std::array<UiVertex, 144> posed;
                for (size_t i = 0; i < vertices.size(); ++i) {
                    const auto& v = vertices[i];
                    const auto p = bones[v.bone] * glm::vec4(v.x, v.y, v.z, 1);
                    posed[i] = {p.x, p.y, p.z, 0xffffffffu, v.u, v.v};
                }
                draw.mesh = ctx.UiCreateFrameQuadMesh(posed.data(), posed.size());
                if (!draw.mesh)
                    return false;
                ++cpu;
            }
            const int width = std::min(count, 80);
            const float row = float(index / width);
            const float z = 20 + row * .9f;
            const float x =
                (float(index % width) - float(width - 1) * .5f) * std::min(1.05f, z * 1.5f / width);
            const auto model = glm::translate(identity, glm::vec3(x, 96 + row * .12f, z));
            std::memcpy(draw.model, &model[0][0], sizeof(draw.model));
            ctx.UiSubmit(UiLayer::World, draw);
            return true;
        }
    };
}
