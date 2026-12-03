#pragma once
#include <string>

namespace perlin::paths {
    void RememberExecutablePath(const char* argv0);
    std::string ExePath();
    std::string ExeDir();
    std::string DataDir();
    void EnsureDir(const std::string& dir);
}
