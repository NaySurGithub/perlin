#include "client/ui/draw/SceneView.hpp"

#include <cstdio>
#include <cstdlib>

using namespace perlin;
using namespace perlin::ui;
using namespace perlin::ui::draw;

namespace {
    struct Source final : TextureSource {
        int reads = 0;
        TexInfo Get(const std::string&) override {
            ++reads;
            return {1, 16, 16};
        }
        int Device() const override {
            return 2;
        }
    };
    int measurements = 0;
    void Check(bool ok, const char* message) {
        if (!ok) {
            std::fprintf(stderr, "%s\n", message);
            std::abort();
        }
    }
}

// Deterministic text metrics keep the scene test independent of installed resource packs.
namespace perlin::ui::draw {
    Face FaceFromFamily(const std::string&, float, bool, bool) {
        return {};
    }
    FontMetrics MetricsFor(const Face&) {
        return {};
    }
    float ExactStringWidth(const Face&, std::string_view text) {
        ++measurements;
        return 6.f * static_cast<float>(text.size());
    }
    float EmitText(const Face&, std::string_view, float, float, Color, TextSink&) {
        return 0;
    }
    uint32_t FontStamp() {
        return 1;
    }
}

int main() {
    Source source;
    std::vector<Batch> batches;
    Canvas c(source, batches);
    c.PushClip(0, 0, 220, 240);
    for (int i = 0; i < 150; ++i) {
        const float y = static_cast<float>(i * 20 - 600);
        c.Solid(0, y, 200, 18, {30, 60, 50, 230});
        for (int k = 0; k < 16; ++k)
            c.Quad(2, static_cast<float>(k * 7 + 8), y + 4, 6, 8, 0, 0, 1, 1, 0xffffffff);
    }
    Check(batches.size() == 2 && batches[0].vertices.size() == 48 && batches[1].vertices.size() == 768 &&
              source.reads == 1,
          "Clipped list emitted hidden rows");
    c.PushClip(400, 400, 420, 420);
    c.Quad(1, 0, 0, 500, 500, 0, 0, 1, 1, 0xffffffff);
    Check(c.ClipEmpty() && batches.size() == 2, "Empty nested clip");
    c.PopClip();
    batches.clear();
    auto quad = [&](uint32_t texture, float x) {
        c.Quad(texture, x, 12, 10, 12, 0, 0, 1, 1, 0x80808080);
    };
    quad(1, 0);
    quad(2, 9);
    quad(1, 18);
    Check(batches.size() == 3 && batches[1].texture == 2, "Overlapping alpha layers reordered");
    quad(1, 220);
    quad(1, -10);
    c.Quad(2, 1, 1, 2, 2, 0, 0, 1, 1, 0);
    Check(batches.back().vertices.size() == 4 && batches.size() == 3, "Invisible quad");
    quad(1, 219.75f);
    Check(batches.back().vertices.size() == 8, "Partially visible geometry culled");
    c.SetShift(0);
    quad(1, 500);
    Check(batches.size() == 4 && batches.back().shift == 0, "Movable geometry culled");
    c.SetShift(-1);
    c.SetLayer(UiLayer::Top);
    quad(1, 25);
    c.PopClip();
    quad(1, 50);
    Check(batches.size() == 6 && !batches.back().scissor, "Layer or clip barrier lost");
    c.SetLayer(UiLayer::Gui);
    quad(1, 70);
    Check(batches.size() == 7, "Layer boundary lost");

    Scene scene;
    auto& label = scene.nodes.emplace_back();
    label.kind = SceneNode::Label;
    label.w = 120;
    label.runs.emplace_back().text = "Sample";
    Rendered out;
    RenderScene(scene, {}, source, 320, 240, out);
    Check(measurements == 1 && HitTest(out, 1, 1) == 0, "Label measured twice or lost its hit box");
    label.x = 50;
    RenderScene(scene, {}, source, 320, 240, out);
    Check(measurements == 2 && HitTest(out, 1, 1) < 0 && HitTest(out, 51, 1) == 0,
          "Stale label geometry after a scene change");
}
