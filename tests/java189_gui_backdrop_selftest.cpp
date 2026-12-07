#include "client/ui/SceneKit.hpp"
#include <cstdlib>
#include <iostream>
using namespace perlin::ui;
int main() {
    int checks = 0;
    const auto check = [&](bool ok) { ++checks; if (!ok) { std::cerr << "backdrop check " << checks << " failed\n"; std::exit(1); } };
    for (auto theme : {Theme::Inventory, Theme::Chest, Theme::Creative}) {
        for (float w : {240.f, 426.f, 1280.f}) for (float h : {200.f, 360.f, 720.f}) {
            SceneDoc doc; doc.scene.theme = theme;
            SceneBuilder builder(doc.scene.nodes);
            kit::JavaContainerBackdrop(builder, w, h);
            kit::Rect(builder, 20, 20, 176, 166, "#c6c6c6ff", "2", {}, "panel");
            const auto& nodes = doc.scene.nodes;
            check(nodes.size() == 2);
            check(nodes.front().kind == SceneNode::Gradient && nodes.front().id == "dim");
            check(nodes.front().x == 0 && nodes.front().y == 0 && nodes.front().w == w && nodes.front().h == h);
            check(nodes.front().decorator == "vertical-gradient(#101010c0 #101010d0)");
            check(nodes.back().id == "panel" && nodes.back().z == "2");
        }
    }
    std::cout << checks << " Java backdrop scene checks passed\n";
}
