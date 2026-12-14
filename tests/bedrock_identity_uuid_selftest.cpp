#ifdef NDEBUG
#undef NDEBUG
#endif
#include "network/Uuid.hpp"
#include <array>
#include <cassert>
#include <iostream>
#include <set>
#include <thread>
#include <vector>

int main() {
    using namespace perlin::net;
    std::array<uint8_t, 16> bytes{};
    bytes.fill(0xff);
    assert(FormatUuidV4(bytes) == "ffffffff-ffff-4fff-bfff-ffffffffffff");
    bytes.fill(0);
    assert(FormatUuidV4(bytes) == "00000000-0000-4000-8000-000000000000");
    const auto id = ParseWireUuidKey("00112233445566778899aabbccddeeff");
    assert(id && id->bytes[0] == 0 && id->bytes[1] == 0x11 && id->bytes[15] == 0xff);
    assert(!ParseWireUuidKey("00112233445566778899aabbccddeefg"));
    assert(!ParseWireUuidKey("00000000000000000000000000000000"));
    assert(!ParseWireUuidKey("1234"));
    std::array<std::vector<Uuid>, 8> groups;
    std::vector<std::thread> threads;
    for (auto& group : groups)
        threads.emplace_back([&group] {
            for (int i = 0; i < 2048; ++i)
                group.push_back(RandomUuidV4());
        });
    for (auto& thread : threads)
        thread.join();
    std::set<std::array<uint8_t, 16>> seen;
    for (const auto& group : groups)
        for (const auto& uuid : group) {
            assert((uuid.bytes[9] & 0xf0) == 0x40);
            assert((uuid.bytes[7] & 0xc0) == 0x80);
            assert(seen.insert(uuid.bytes).second);
        }
    std::cout << seen.size() << " distinct concurrent UUIDs; version, variant and wire-byte tests passed\n";
}
