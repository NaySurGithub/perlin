#include "client/ui/ModCardLayout.hpp"
#include <cstdlib>
#include <iostream>
using namespace perlin::ui;
static void Check(bool ok) {
    if (!ok)
        std::abort();
}
int main() {
    size_t count = 0;
    for (int w = 0; w <= 1500; ++w)
        for (int badge : {0, 1, 10, 30, 100, 300, 10000}) {
            auto l = PlaceModHeader(7, float(w), float(badge));
            Check(l.titleX == 7 && l.titleW >= 0 && l.badgeW >= 0 && l.titleX + l.titleW <= l.badgeX &&
                  l.badgeX + l.badgeW <= 7 + w);
            ++count;
        }
    constexpr auto t = DefaultModIcon();
    int white = 0;
    for (int y = 0; y < 16; ++y)
        for (int x = 0; x < 16; ++x) {
            int i = (y * 16 + x) * 4, j = ((15 - y) * 16 + 15 - x) * 4;
            for (int c = 0; c < 4; ++c)
                Check(t[i + c] == t[j + c]);
            bool isWhite = t[i] == 255 && t[i + 1] == 255;
            white += isWhite;
            Check(isWhite ==
                  (x >= 3 && x <= 12 && ((y >= 3 && y <= 4) || (y >= 7 && y <= 8) || (y >= 11 && y <= 12))));
        }
    Check(white == 60);
    std::cout << count << " mod title/badge layout combinations and centered icon passed\n";
}
