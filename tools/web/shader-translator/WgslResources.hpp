#pragma once
#include <string>
#include <unordered_set>
#include <cstdint>

namespace perlin::jshader {
    // Normalize Tint's resource declarations for Conduit's WGSL reflection and
    // adapt GLSL sampler2D reads of single-mip depth attachments to WGSL.
    bool AdaptWgslResources(std::string& wgsl, const std::unordered_set<uint32_t>& depthSlots,
                            std::string& error);
}
