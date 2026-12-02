#pragma once
#include <cstdint>
#include <cstring>
#if defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#elif defined(__ARM_NEON) && defined(__aarch64__)
#include <arm_neon.h>
#endif

namespace perlin::mesh {
    // Terrain channels are bytes (0..255), gradients are -255..255,
    // and rectangle offsets are at most 15. All sums fit in signed 16 bits.
    // Copy exactly six lanes: no read into neighbouring fields or padding.
    inline bool ContinueChannels(const int16_t* at, const int16_t* a, const int16_t* b,
                                 const int16_t* other, const int16_t* oa, const int16_t* ob,
                                 int dx, int dy) {
#if defined(__SSE2__) || defined(_M_X64)
        auto load = [](const int16_t* x) { __m128i r = _mm_setzero_si128(); std::memcpy(&r, x, 12); return r; };
        const auto av = load(a), bv = load(b);
        const auto expected = _mm_add_epi16(load(at), _mm_add_epi16(
            _mm_mullo_epi16(av, _mm_set1_epi16(static_cast<int16_t>(dx))),
            _mm_mullo_epi16(bv, _mm_set1_epi16(static_cast<int16_t>(dy)))));
        const auto match = _mm_and_si128(_mm_cmpeq_epi16(expected, load(other)),
            _mm_and_si128(_mm_cmpeq_epi16(av, load(oa)), _mm_cmpeq_epi16(bv, load(ob))));
        return _mm_movemask_epi8(match) == 0xffff;
#elif defined(__ARM_NEON) && defined(__aarch64__)
        auto load = [](const int16_t* x) { int16x8_t r = vdupq_n_s16(0); std::memcpy(&r, x, 12); return r; };
        const auto av = load(a), bv = load(b);
        const auto expected = vaddq_s16(load(at), vaddq_s16(vmulq_n_s16(av, static_cast<int16_t>(dx)),
                                                            vmulq_n_s16(bv, static_cast<int16_t>(dy))));
        return vminvq_u16(vandq_u16(vceqq_s16(expected, load(other)),
            vandq_u16(vceqq_s16(av, load(oa)), vceqq_s16(bv, load(ob))))) == 0xffff;
#else
        for (int k = 0; k < 6; ++k)
            if (oa[k] != a[k] || ob[k] != b[k] || other[k] != at[k] + dx*a[k] + dy*b[k]) return false;
        return true;
#endif
    }
}
