#include "network/RakNet.hpp"
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <thread>

// Run against tests/rak/mtu_harness.py, which enforces the simulated path MTU
// and drops an initial reliable datagram on each direction of the connection.
int main(int argc, char** argv) {
    perlin::RakNet rak;
    const auto port = static_cast<uint16_t>(argc > 1 ? std::atoi(argv[1]) : 19234);
    if (!rak.Connect("127.0.0.1", port)) {
        std::cerr << rak.LastError() << '\n';
        return 1;
    }
    std::vector<uint8_t> login(100000);
    for (size_t i = 0; i < login.size(); ++i) login[i] = static_cast<uint8_t>(i * 7 + i / 251);
    if (!rak.SendReliable(login)) return 2;
    auto receive = [&](const std::vector<uint8_t>& expected) {
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(15);
        std::vector<uint8_t> got;
        while (rak.IsConnected() && std::chrono::steady_clock::now() < until) {
            if (rak.TryReceive(got)) return got == expected;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        std::cerr << "receive timeout: " << rak.LastError() << '\n';
        return false;
    };
    if (!receive(login)) return 3;
    // More than 512 fragments even at MTU 1200.
    std::vector<uint8_t> pack(900000);
    for (size_t i = 0; i < pack.size(); ++i) pack[i] = static_cast<uint8_t>(i * 7 + i / 251);
    if (!rak.SendReliable({'P', 'A', 'C', 'K'}) || !receive(pack)) return 4;
    rak.Disconnect();
    std::cout << "rak_mtu_selftest: ok\n";
    return 0;
}
