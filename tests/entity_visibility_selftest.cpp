#include "client/systems/model/EntityVisibility.hpp"
#include <iostream>
#include <limits>
using namespace perlin::entity;
#define CHECK(x) do { if (!(x)) { std::cerr << "failed: " #x "\n"; return 1; } } while (false)
int main() {
    constexpr uint64_t invisible = 1ull << 5, canShow = 1ull << 14, alwaysShow = 1ull << 15;
    CHECK(!HiddenByMetadata(0, 1));
    CHECK(HiddenByMetadata(invisible, 1));
    CHECK(HiddenByMetadata(canShow | invisible, 1));
    CHECK(HiddenByMetadata(0, 0));
    CHECK(HiddenByMetadata(0, -1));
    CHECK(HiddenByMetadata(0, std::numeric_limits<float>::quiet_NaN()));
    CHECK(!NameAllowedByMetadata(invisible | alwaysShow, 1, true));
    CHECK(!NameAllowedByMetadata(alwaysShow, 0, true));
    CHECK(!NameAllowedByMetadata(0, 1, true));
    CHECK(NameAllowedByMetadata(0, 1, false));
    CHECK(NameAllowedByMetadata(canShow, 1, true));
    CHECK(NameAllowedByMetadata(alwaysShow, 1, true));
    std::cout << "entity visibility passed\n";
}
