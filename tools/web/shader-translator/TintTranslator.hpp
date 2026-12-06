#pragma once
#include <cstdint>
#include <string>
#include <vector>
namespace perlin::jshader {
    bool TranslateWithTint(const std::vector<uint32_t>& words, std::string& wgsl, std::string& error);
}
