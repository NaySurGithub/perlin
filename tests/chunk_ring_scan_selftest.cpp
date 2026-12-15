#include "client/systems/multiplayer/bedrock/ChunkRingScan.hpp"
#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <utility>
#include <vector>
int main() {
    for (int radius = 0; radius <= 64; ++radius) {
        std::vector<std::pair<int,int>> expected, actual;
        for (int ring = 0; ring <= radius; ++ring)
            for (int dx = -ring; dx <= ring; ++dx)
                for (int dz = -ring; dz <= ring; ++dz)
                    if (std::max(std::abs(dx), std::abs(dz)) == ring && dx*dx + dz*dz <= radius*radius)
                        expected.emplace_back(dx,dz);
        perlin::bedrock::VisitChunkRings(radius,[&](int x,int z){actual.emplace_back(x,z); return true;});
        if (actual != expected) return 1;
        actual.clear();
        perlin::bedrock::VisitChunkRings(radius,[&](int x,int z){actual.emplace_back(x,z); return actual.size()<48;});
        expected.resize(std::min<size_t>(48,expected.size()));
        if (actual != expected) return 2;
    }
    std::cout << "65 chunk radii: exact search order and budget passed\n";
}
