#include "client/systems/renderer/gpu/MenuBlurKernel.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <random>
using perlin::gpu::BuildMenuBlurKernel;
int main() {
    std::mt19937 rng(8675309);
    std::uniform_real_distribution<float> value(0, 1), radius(.011f, 32.f);
    constexpr std::array<double, 5> weights{.2270270270, .1945945946, .1216216216, .0540540541, .0162162162};
    unsigned accepted = 0;
    double worst = 0;
    for (int i = 0; i < 40000; ++i) {
        std::array<float, 33> img{};
        for (auto& v : img)
            v = value(rng);
        const float r = i < 32 ? float(i + 1) : radius(rng);
        const auto k = BuildMenuBlurKernel(r);
        if (!k.pairs)
            continue;
        ++accepted;
        const int pos = int(rng() % img.size());
        auto sample = [&](double p) {
            const int lo = int(std::floor(p));
            const double f = p - lo;
            return (1 - f) * img[std::clamp(lo, 0, 32)] + f * img[std::clamp(lo + 1, 0, 32)];
        };
        double a = weights[0] * sample(pos), b = k.weights[0] * sample(pos);
        for (unsigned j = 1; j <= 4; ++j) {
            const double d = double(r) * j / 4;
            a += weights[j] * (sample(pos + d) + sample(pos - d));
        }
        for (unsigned j = 1; j <= k.pairs; ++j) {
            const double d = k.offsets[j];
            b += k.weights[j] * (sample(pos + d) + sample(pos - d));
        }
        worst = std::max(worst, std::abs(a - b));
        if (std::abs(a - b) > 2e-6)
            return 1;
    }
    if (!accepted || BuildMenuBlurKernel(40).pairs || BuildMenuBlurKernel(0).pairs)
        return 2;
    std::printf("%u accepted blur kernels, max error %.9g\n", accepted, worst);
    for (float r : {2.f, 4.f, 6.f, 8.f, 12.f, 16.f}) {
        auto k = BuildMenuBlurKernel(r);
        std::printf("radius %.0f: %u samples\n", r, k.pairs ? 2 * k.pairs + 1 : 9);
    }
}
