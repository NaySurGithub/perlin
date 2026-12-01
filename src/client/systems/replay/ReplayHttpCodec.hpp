#pragma once
#include "perlin/abi.hpp"
#include <string>
#include <string_view>
namespace perlin::replay::http {
    bool ReadAction(std::string_view text, abi::ReplayActionData& out);
    std::string WriteResult(const abi::ReplayCommandInfo& result);
    std::string WriteState(const abi::ReplayStateInfo& state);
    std::string WriteTimeline(const abi::ReplayTimelineData& timeline);
}
