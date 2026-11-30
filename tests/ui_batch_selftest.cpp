#include "client/systems/renderer/gpu/JavaPack.hpp"
#include "client/systems/renderer/gpu/PackVertex.hpp"
#include "client/systems/gfx/Frustum.hpp"
#include "client/systems/renderer/gpu/RenderContext_rhi.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>

using namespace perlin;

static bool PackMeshNormals() {
    // Split the cube faces as a UV-mapped mesh would. Only one corner touches the second box.
    constexpr int faces[6][4] = {{4, 5, 6, 7}, {1, 0, 3, 2}, {0, 4, 7, 3},
                                  {5, 1, 2, 6}, {3, 7, 6, 2}, {0, 1, 5, 4}};
    const glm::vec3 corners[] = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0},
                                 {0, 0, 1}, {1, 0, 1}, {1, 1, 1}, {0, 1, 1}};
    std::vector<UiVertex> vertices;
    std::vector<uint32_t> indices;
    for (int box = 0; box < 2; box++) {
        for (const auto& face : faces) {
            const auto start = static_cast<uint32_t>(vertices.size());
            for (const int corner : face) {
                glm::vec3 p = corners[corner];
                if (box == 1)
                    p = p * glm::vec3(1, 1, 4) + glm::vec3(1);
                vertices.push_back({p.x, p.y, p.z, 0xFFFFFFFFu, p.x, p.y});
            }
            indices.insert(indices.end(), {start, start + 1, start + 2, start, start + 2, start + 3});
        }
    }

    const glm::mat4 identity(1.0f);
    const auto normalZ = [&](const float* faceToward) {
        std::vector<uint8_t> packed;
        gpu::JavaPack::BuildVertices(vertices.data(), vertices.size(), indices.data(), indices.size(),
                                     glm::value_ptr(identity), 0, 15, packed, nullptr, faceToward);
        uint16_t z = 0;
        if (packed.size() >= gpu::kPackVertexBytes)
            std::memcpy(&z, packed.data() + gpu::kNormal + 2 * sizeof(uint16_t), sizeof(z));
        return z;
    };
    constexpr uint16_t positiveOne = 0x3c00, negativeOne = 0xbc00;
    const float behind[] = {0, 0, 0};
    if (normalZ(nullptr) != positiveOne || normalZ(behind) != negativeOne)
        return false;

    // Leave only the first box's front quad and the second box's faces.
    indices.erase(indices.begin() + 6, indices.begin() + 36);
    return normalZ(nullptr) == negativeOne;
}

int main(int argc, char** argv) {
    if (!PackMeshNormals()) {
        std::puts("FAIL shader pack normals on split faces and planar components");
        return 1;
    }
    if (argc < 2)
        return 2;
    std::ifstream in(argv[1], std::ios::binary);
    const std::vector<uint8_t> pack{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    gpu::GpuSettings settings;
    settings.api = conduit::api_from_id("null");
    settings.width = 320;
    settings.height = 240;
    settings.offscreen = true;
    settings.validation = true;
    RenderContext_rhi ctx;
    std::string error;
    if (!ctx.InitializeOffscreen(settings, pack, &error)) {
        std::printf("no device: %s\n", error.c_str());
        return 77;
    }
    const UiVertex quad[4] = {{0, 0, 0, 0xFFFFFFFFu, 0, 0}, {1, 0, 0, 0xFFFFFFFFu, 1, 0},
                              {1, 1, 0, 0xFFFFFFFFu, 1, 1}, {0, 1, 0, 0xFFFFFFFFu, 0, 1}};
    const uint32_t idx[6] = {0, 1, 2, 0, 2, 3};
    const uint32_t mesh = ctx.UiCreateMesh(quad, 4, idx, 6);
    std::vector<uint8_t> px(16 * 16 * 4, 255);
    const uint32_t tex = ctx.UiCreateTexture(16, 16, px.data(), false);

    FrameParams f{};
    const glm::mat4 view = glm::lookAt(glm::vec3(0, 2, -10), glm::vec3(0, 0, 0), glm::vec3(0, 1, 0));
    const glm::mat4 proj = glm::perspectiveRH_ZO(glm::radians(70.0f), 4.0f / 3.0f, 0.05f, 300.0f);
    const glm::mat4 vp = proj * view;
    std::memcpy(f.viewProjection, glm::value_ptr(vp), 64);
    std::memcpy(f.skyViewProjection, glm::value_ptr(vp), 64);
    std::memcpy(f.view, glm::value_ptr(view), 64);
    std::memcpy(f.projection, glm::value_ptr(proj), 64);
    f.renderScale = 1.0f;
    std::memset(f.lightmap, 255, sizeof(f.lightmap));
    uint64_t lastDraws = 0, lastIndirect = 0;
    for (int frame = 0; frame < 3; frame++) {
        ctx.BeginFrame(f);
        for (int i = 0; i < 200; i++) {
            UiDraw d;
            d.material = i < 150 ? DrawMaterial::Entity : DrawMaterial::Particle;
            d.mesh = mesh;
            d.texture = tex;
            d.depth = true;
            const glm::mat4 m = glm::translate(glm::mat4(1.0f), glm::vec3((i % 20) - 10.0f, 0.0f, i < 100 ? 5.0f : -60.0f));
            std::memcpy(d.model, glm::value_ptr(m), 64);
            ctx.UiSubmit(UiLayer::World, d);
        }
        for (int i = 0; i < 100; i++) {
            UiDraw d;
            d.mesh = mesh;
            d.texture = tex;
            const glm::mat4 m = glm::scale(glm::translate(glm::mat4(1.0f), glm::vec3(i * 3.0f, 10.0f, 0.0f)), glm::vec3(8.0f));
            std::memcpy(d.model, glm::value_ptr(m), 64);
            ctx.UiSubmit(UiLayer::Gui, d);
        }
        const auto before = ctx.Gpu().Dev().stats();
        ctx.EndFrame();
        const auto after = ctx.Gpu().Dev().stats();
        lastDraws = after.draws - before.draws;
        lastIndirect = after.indirect_draws - before.indirect_draws;
    }
    std::printf("draws %llu, indirect %llu\n", static_cast<unsigned long long>(lastDraws),
                static_cast<unsigned long long>(lastIndirect));
    const bool batching = std::getenv("PERLIN_NO_GPU_UI") == nullptr;
    const bool ok = batching ? lastIndirect >= 3 : lastDraws >= 300;
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", batching ? "ui draws batch into multi draws" : "fallback draws one by one");
    return ok ? 0 : 1;
}
