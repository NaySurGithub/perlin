// Built as Linux x86-64 on a non-x86 host, then run by the packaged Box64.
// Exercise native wrappers, emulated libstdc++/libgcc, threading and unwinding.
#include <atomic>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>

int main() {
    std::atomic<int> count{0};
    std::thread worker([&] { for (int i = 0; i < 10000; ++i) ++count; });
    for (int i = 0; i < 10000; ++i) ++count;
    worker.join();
    if (count != 20000) return 1;
    try { throw std::runtime_error(std::string("Perlin ") + "BDS runtime"); }
    catch (const std::runtime_error& error) {
        if (std::string(error.what()) != "Perlin BDS runtime") return 2;
    }
    std::cout << "Perlin Box64 guest smoke: ok\n";
}
