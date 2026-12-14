#include "client/systems/javashaders/ProgramSet.hpp"
#include "client/systems/javashaders/PipelineConfig.hpp"
#include <algorithm>
#include <cstdio>
#include <map>
#include <memory>
#include <string>
#include <vector>

using namespace perlin::jshader;
namespace {
    class MemoryPack final : public PackSource {
    public:
        std::map<std::string, std::string> files;
        bool Exists(const std::string& path) const override { return files.contains(path); }
        bool Read(const std::string& path, std::string& out) const override {
            const auto it = files.find(path);
            if (it == files.end()) return false;
            out = it->second;
            return true;
        }
        std::vector<std::string> List(const std::string& dir) const override {
            std::vector<std::string> out;
            for (const auto& [path, data] : files)
                if (dir.empty() || path.starts_with(dir + "/")) out.push_back(path);
            return out;
        }
        std::string Name() const override { return "fixture"; }
    };
}
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #x); return 1; } } while (false)
int main() {
    auto pack = std::make_shared<MemoryPack>();
    pack->files = {{"shaders.properties", "iris.features.required=COMPUTE_SHADERS\n"
        "iris.features.optional=CUSTOM_IMAGES\n"
        "RT_STEPS.values=8 16 32\ncolortex4Format=RGBA16F\nclear.colortex4=false\n"
        "shadowDistance=128\nshadowHardwareFiltering=true\n"
        "sliders=RT_STEPS EXPOSURE\nEXPOSURE=1.0\nEXPOSURE.min=0.2\nEXPOSURE.max=3.0\n"},
        {"setup_b.csh", "#version 430\n#ifndef RT_STEPS\n#define RT_STEPS 16\n#endif\nvoid main() {}\n"},
        {"composite2_a.csh", "#version 430\nvoid main() {}\n"},
        {"world0/composite2_a.csh", "#version 430\n// dimension\nvoid main() {}\n"},
        {"gbuffers_terrain.tcs", "#version 430\nvoid main() {}\n"},
        {"gbuffers_terrain.tes", "#version 430\nvoid main() {}\n"},
        {"gbuffers_water.tcs", "#include \"missing.glsl\"\n"},
        {"final.fsh", "#version 330\n#define EXPOSURE 1.0\n"
         "const bool colortex2MipmapEnabled = false;\nvoid main() {}\n"},
        {"deferred.fsh", "#version 330\nconst bool colortex2MipmapEnabled = true;\nconst bool gaux1MipmapEnabled = true;\nvoid main() {}\n"}};
    const MacroMap caps{{"IRIS_FEATURE_COMPUTE_SHADERS", ""}, {"IRIS_FEATURE_CUSTOM_IMAGES", ""},
                        {"IRIS_FEATURE_ENTITY_TRANSLUCENT", ""}};
    ShaderPackInstance instance(pack, {{"RT_STEPS", "32"}}, caps);
    CHECK(instance.MissingFeatures().empty());
    CHECK(instance.ActiveFeatures().contains("COMPUTE_SHADERS"));
    CHECK(instance.ActiveFeatures().contains("CUSTOM_IMAGES"));
    CHECK(!instance.EngineMacros().contains("IRIS_FEATURE_ENTITY_TRANSLUCENT"));
    CHECK(instance.Macros().at("RT_STEPS") == "32");
    CHECK(std::ranges::any_of(instance.Options(), [](const ShaderOption& opt) {
        return opt.name == "RT_STEPS" && opt.values.size() == 3 && opt.defaultValue == "16";
    }));
    CHECK(instance.PassChain("setup") == std::vector<std::string>{"setup"});
    auto setup = instance.Program("setup");
    CHECK(setup->found && setup->compute.size() == 1 && setup->compute[0].ok);
    CHECK(setup->compute[0].text.contains("#define RT_STEPS 32"));
    CHECK(instance.ProgramExists("gbuffers_terrain"));
    CHECK(instance.Program("gbuffers_terrain")->HasTessellation());
    CHECK(instance.Program("gbuffers_terrain")->tessControl.ok);
    CHECK(instance.Program("gbuffers_water")->HasTessellation());
    CHECK(!instance.Program("gbuffers_water")->tessControl.ok);
    CHECK(ColorBufferIndex("colortex15") == 15 && ColorBufferIndex("gaux4") == 7);
    CHECK(ColorBufferIndex("gnormal") == 2 && ColorBufferIndex("composite") == 3);
    CHECK(ColorBufferIndex("colortex16") == -1 && ColorBufferIndex("colortex") == -1);
    auto config = ParsePipelineConfig(instance);
    CHECK(config.color[4].format == BufferFormat::RGBA16F && !config.color[4].clear);
    CHECK(config.color[2].mipmap && config.color[4].mipmap);
    CHECK(config.shadowDistance == 128 && config.shadowHardwareFiltering[0] && config.shadowHardwareFiltering[1]);
    const auto sky = instance.Program("gbuffers_skybasic");
    CHECK(sky->found && sky->sourceName == "builtin_fixed_function");
    CHECK(sky->fragment.text.contains("gl_FragData[0]") && !sky->fragment.text.contains("sampler2D"));
    const auto hand = instance.Program("gbuffers_hand");
    CHECK(hand->found && hand->fragment.text.contains("texture2D(gtexture"));
    CHECK(hand->drawBuffers == std::vector<int>{0});
    CHECK(!instance.Program("composite99")->found);
    CHECK(!instance.Program("shadow")->found);
    CHECK(instance.Program("gbuffers_terrain")->sourceName == "gbuffers_terrain");
    CHECK(instance.Program("deferred")->colorMips[2] && instance.Program("deferred")->colorMips[4]);
    CHECK(!instance.Program("final")->colorMips[2]);
    pack->files["world1/composite.fsh"] = "#incude \"/settings.glsl\"\nvoid main() {}\n";
    pack->files["Settings.glsl"] = "// shader settings\n";
    instance.Reload({});
    instance.SetDimension("world1");
    CHECK(instance.Program("composite")->fragment.ok);
    CHECK(instance.Program("composite")->fragment.text.contains("// shader settings"));
    instance.SetDimension("world0");
    CHECK(instance.PassChain("composite") == std::vector<std::string>{"composite2"});
    CHECK(instance.Program("composite2")->compute[0].text.contains("// dimension"));
    instance.Reload({{"RT_STEPS", "not-a-choice"}});
    CHECK(instance.Macros().at("RT_STEPS") == "16");
    CHECK(instance.Program("setup")->compute[0].text.contains("#define RT_STEPS 16"));
    CHECK(std::ranges::any_of(instance.Options(), [](const ShaderOption& opt) {
        return opt.name == "EXPOSURE" && opt.values.size() > 2 && opt.values.front() == "0.2" &&
               opt.values.back() == "3.0" &&
               std::ranges::find(opt.values, "1.0") != opt.values.end();
    }));
    instance.Reload({{"EXPOSURE", "0.62"}});
    CHECK(instance.Macros().at("EXPOSURE") == "0.62");
    CHECK(instance.Program("final")->fragment.text.contains("#define EXPOSURE 0.62"));
    instance.Reload({{"EXPOSURE", "-1.0"}});
    CHECK(instance.Macros().at("EXPOSURE") == "1.0");
    CHECK(instance.Program("final")->fragment.text.contains("#define EXPOSURE 1.0"));
    pack->files["shaders.properties"] += "iris.features.required=COMPUTE_SHADERS TESSELLATION_SHADERS\n";
    instance.Reload({});
    CHECK(instance.MissingFeatures() == std::vector<std::string>{"TESSELLATION_SHADERS"});
    CHECK(!instance.FirstError().empty());
    std::puts("java shader capability selftest passed");
}
