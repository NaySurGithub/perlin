#include "client/systems/resources/BundledShaderPack.hpp"

#include <utility>

namespace perlin {
    namespace {
        const char* const kBundledMeta = R"({
  "name": "Vibrant Visuals",
  "description": "Original Vibrant Visuals lighting: warm sun, cool pixel shadows, transparent water, illuminated clouds and atmospheric scattering",
  "shadows": true,
  "shadowMapSize": 2048,
  "shadowDistance": 128,
  "vanillaClouds": false,
  "sceneCopy": true,
  "skyBox": true,
  "settings": [
    {"group": "Lighting", "id": "vvSun", "slot": 3, "label": "Sunlight Intensity", "min": 0.25, "max": 3.0, "step": 0.25, "default": 1.0},
    {"id": "vvAmbient", "slot": 4, "label": "Sky Light Intensity", "min": 0.25, "max": 3.0, "step": 0.25, "default": 0.95},
    {"id": "vvBlock", "slot": 5, "label": "Block Light Intensity", "min": 0.25, "max": 3.0, "step": 0.25, "default": 1.0},
    {"id": "vvNight", "slot": 27, "label": "Night Brightness", "min": 0.25, "max": 3.0, "step": 0.25, "default": 1.0},
    {"group": "Shadows", "id": "vvShadowFilter", "slot": 12, "label": "Shadow Filtering", "min": 0, "max": 3, "step": 1, "default": 1, "labels": ["Hard", "Soft", "Softer", "Softest"]},
    {"id": "vvShadowSoftness", "slot": 13, "label": "Shadow Softness", "min": 0.25, "max": 3.0, "step": 0.25, "default": 1.0},
    {"id": "vvShadowStrength", "slot": 14, "label": "Shadow Darkness", "min": 0.0, "max": 1.0, "step": 0.05, "default": 1.0},
    {"id": "vvCloudShadows", "slot": 10, "label": "Cloud Shadows", "type": "toggle", "default": 0},
    {"id": "vvCloudShadowStrength", "slot": 31, "label": "Cloud Shadow Darkness", "min": 0.0, "max": 2.0, "step": 0.1, "default": 1.0},
    {"group": "Sky & Clouds", "id": "vvClouds", "slot": 9, "label": "Clouds", "type": "toggle", "default": 1},
    {"id": "vvCloudQuality", "slot": 15, "label": "Cloud Quality", "min": 0, "max": 2, "step": 1, "default": 2, "labels": ["Low", "Medium", "High"]},
    {"id": "vvCloudOpacity", "slot": 16, "label": "Cloud Density", "min": 0.25, "max": 2.0, "step": 0.05, "default": 1.0},
    {"id": "vvCloudThickness", "slot": 17, "label": "Cloud Thickness", "min": 2, "max": 12, "step": 1, "default": 4},
    {"id": "vvCloudGlow", "slot": 18, "label": "Cloud Edge Glow", "min": 0.0, "max": 2.0, "step": 0.1, "default": 1.2},
    {"id": "vvSkyBrightness", "slot": 30, "label": "Sky Brightness", "min": 0.5, "max": 2.0, "step": 0.05, "default": 1.05},
    {"id": "vvSunSize", "slot": 24, "label": "Sun & Moon Size", "min": 0.5, "max": 2.0, "step": 0.1, "default": 1.0},
    {"id": "vvSunGlow", "slot": 25, "label": "Sun Glow", "min": 0.0, "max": 2.0, "step": 0.1, "default": 1.0},
    {"id": "vvStars", "slot": 26, "label": "Star Brightness", "min": 0.0, "max": 2.0, "step": 0.1, "default": 1.0},
    {"id": "vvFog", "slot": 7, "label": "Haze", "min": 0.0, "max": 3.0, "step": 0.25, "default": 1.0},
    {"group": "Water", "id": "vvReflections", "slot": 8, "label": "Reflections", "min": 0, "max": 3, "step": 1, "default": 2, "labels": ["Sky Only", "Low", "Medium", "High"]},
    {"id": "vvReflectedClouds", "slot": 23, "label": "Reflected Clouds", "type": "toggle", "default": 1},
    {"id": "vvWaterClarity", "slot": 19, "label": "Water Clarity", "min": 0.25, "max": 3.0, "step": 0.25, "default": 1.50},
    {"id": "vvWaterWaves", "slot": 20, "label": "Wave Strength", "min": 0.0, "max": 2.0, "step": 0.1, "default": 0.65},
    {"id": "vvRefraction", "slot": 22, "label": "Refraction", "min": 0.0, "max": 2.0, "step": 0.1, "default": 1.0},
    {"id": "vvWaterSparkle", "slot": 21, "label": "Sun Sparkles", "min": 0.0, "max": 2.0, "step": 0.1, "default": 1.0},
    {"group": "Foliage", "id": "vvWaving", "slot": 11, "label": "Waving Foliage", "min": 0.0, "max": 2.0, "step": 0.1, "default": 1.0},
    {"id": "vvFoliage", "slot": 6, "label": "Foliage Translucency", "min": 0.0, "max": 2.0, "step": 0.1, "default": 1.0},
    {"group": "Color", "id": "vvExposure", "slot": 0, "label": "Exposure", "min": -2.0, "max": 2.0, "step": 0.25, "default": 0.0},
    {"id": "vvSaturation", "slot": 1, "label": "Saturation", "min": 0.0, "max": 2.0, "step": 0.05, "default": 1.0},
    {"id": "vvContrast", "slot": 2, "label": "Contrast", "min": 0.5, "max": 1.5, "step": 0.05, "default": 1.0},
    {"id": "vvTonemap", "slot": 28, "label": "Tonemapper", "min": 0, "max": 2, "step": 1, "default": 0, "labels": ["Cinematic", "Filmic", "Soft"]},
    {"id": "vvTemperature", "slot": 29, "label": "Color Temperature", "min": -1.0, "max": 1.0, "step": 0.1, "default": 0.0},
    {"group": "Atmosphere & Detail", "id": "vvPixelShadows", "slot": 32, "label": "Pixel-aligned Shadows", "type": "toggle", "default": 1},
    {"id": "vvLightShafts", "slot": 33, "label": "Atmospheric Light Shafts", "min": 0.0, "max": 2.0, "step": 0.1, "default": 0.8},
    {"id": "vvBounceLight", "slot": 34, "label": "Indirect Light", "min": 0.0, "max": 2.0, "step": 0.1, "default": 1.0}
  ],
  "presets": [
    {"name": "Performance",
     "engine": {"shadowQuality": 1, "shadowDistance": 48, "shadowEntities": 0, "bloom": 0},
     "settings": {"vvSaturation": 1.0, "vvReflections": 1, "vvReflectedClouds": 0, "vvShadowFilter": 1, "vvShadowSoftness": 1.0, "vvCloudQuality": 0, "vvCloudShadows": 0, "vvWaving": 0, "vvWaterSparkle": 0.6, "vvLightShafts": 0, "vvBounceLight": 0.5}},
    {"name": "Balanced",
     "engine": {"shadowQuality": 2, "shadowDistance": 0, "shadowEntities": 1, "bloom": 0.4},
     "settings": {"vvSaturation": 1.0, "vvReflections": 2, "vvReflectedClouds": 1, "vvShadowFilter": 1, "vvShadowSoftness": 1.0, "vvCloudQuality": 2, "vvCloudShadows": 0, "vvWaving": 1, "vvWaterSparkle": 1, "vvLightShafts": 0.8, "vvBounceLight": 1}},
    {"name": "Visuals",
     "engine": {"shadowQuality": 4, "shadowDistance": 160, "shadowEntities": 1, "bloom": 0.6},
     "settings": {"vvSaturation": 1.0, "vvReflections": 3, "vvReflectedClouds": 1, "vvShadowFilter": 3, "vvShadowSoftness": 1.2, "vvCloudQuality": 2, "vvCloudShadows": 0, "vvWaving": 1, "vvWaterSparkle": 1, "vvLightShafts": 0.8, "vvBounceLight": 1}}
  ]
})";

    }

    const char* BundledShaderMeta() {
        return kBundledMeta;
    }

    const char* BundledPathTracingMeta() {
        static const std::string meta = [] {
            std::string text(kBundledMeta);
            const auto name = text.find("Vibrant Visuals");
            text.replace(name, std::string("Vibrant Visuals").size(), kPathTracingPackName);
            const auto desc = text.find("Original Vibrant Visuals lighting:");
            const auto end = text.find('"', desc);
            text.replace(desc, end - desc, "Experimental hybrid software ray transport: world-space shadows, material reflections and diffuse light. No hardware RT required. Limited to loaded supported block geometry.");
            text.insert(text.find("\n  \"shadows\""), "\n  \"softwareRayTracing\": true,");
            const auto setDefault = [&](const std::string& id, const std::string& value) {
                const auto at = text.find("\"id\": \"" + id + "\"");
                if (at == std::string::npos) return;
                const auto start = text.find("\"default\": ", at);
                if (start == std::string::npos) return;
                const auto first = start + std::string("\"default\": ").size();
                const auto last = text.find_first_of(",}", first);
                if (last != std::string::npos) text.replace(first, last - first, value);
            };
            setDefault("vvShadowFilter", "0");
            setDefault("vvPixelShadows", "0");
            setDefault("vvSaturation", "1.0");
            setDefault("vvContrast", "1.0");
            setDefault("vvExposure", "-0.25");
            setDefault("vvClouds", "0");
            setDefault("vvWaterWaves", "0.35");
            setDefault("vvWaterClarity", "2.0");
            setDefault("vvReflections", "3");

            setDefault("vvCloudShadows", "0");
            text.insert(text.find("\n  ],\n  \"presets\""), R"meta(,
    {"id": "rtRayBudget", "slot": 35, "label": "Software Ray Quality", "min": 0, "max": 3, "step": 1, "default": 3, "labels": ["Low (16 blocks)", "Medium (32 blocks)", "High (48 blocks + bounce)", "Adaptive (GPU budget)"]})meta");
            // Separate option IDs so changing Vibrant doesn't silently change RTX.
            for (size_t at = 0; (at = text.find("\"vv", at)) != std::string::npos; at += 3)
                text.replace(at + 1, 2, "rt");
            // Every RTX preset uses hard fallback shadows; ray quality is explicit.
            size_t at = 0;
            const char* quality[] = {"0", "3", "2"};
            for (int i = 0; i < 3; ++i) {
                at = text.find("\"rtShadowFilter\": ", at);
                if (at == std::string::npos) break;
                const auto first = at + std::string("\"rtShadowFilter\": ").size();
                const auto last = text.find_first_of(",}", first);
                text.replace(first, last - first, std::string("0, \"rtClouds\": 0, \"rtWaterWaves\": 0.35, \"rtExposure\": -0.25, \"rtRayBudget\": ") + quality[i]);
                at = first + 1;
            }
            return text;
        }();
        return meta.c_str();
    }

    bool BundledShaderBytes(const std::string&, const std::string& shader, const uint8_t*& data,
                            size_t& size) {
        static const uint8_t kMarker[16] = {0, 'S', 'H'};
        if (shader != "vs_terrain")
            return false;
        data = kMarker;
        size = sizeof(kMarker);
        return true;
    }
}
