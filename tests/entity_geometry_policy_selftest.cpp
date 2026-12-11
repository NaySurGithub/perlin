#include "client/systems/entity/GeometryPolicy.hpp"
#include <iostream>
using namespace perlin::entity::policy;
int main() {
    struct Case {
        const char* p;
        const char* b;
        bool match;
    };
    for (const auto& c :
         {Case{"*", "root", true}, Case{"helmet*", "helmet1", true}, Case{"*hat", "myhat", true},
          Case{"*sleeve*", "leftsleeve_overlay", true}, Case{"left*arm*", "left_upperarm", true},
          Case{"left*arm*", "rightarm", false}, Case{"root", "rooted", false}, Case{"", "", true},
          Case{"*", "", true}, Case{"a*b*c", "axbyc", true}, Case{"a*b*c", "axbyd", false}})
        if (BoneMatches(c.p, c.b) != c.match)
            return 1;
    if (!ClassicName("") || !ClassicName("geometry.humanoid.customSlim") || ClassicName("geometry.test:rig"))
        return 2;
    if (!ArmorCoversSkinLayer("hat", true, false, false, false) ||
        ArmorCoversSkinLayer("hat", false, true, true, true) ||
        !ArmorCoversSkinLayer("leftsleeve", false, true, false, false) ||
        !ArmorCoversSkinLayer("rightpants", false, false, false, true) ||
        ArmorCoversSkinLayer("head", true, true, true, true) ||
        ArmorCoversSkinLayer("jacket", false, false, false, true))
        return 3;
    std::cout << "11 wildcard cases and classic rig classification passed\n";
}
