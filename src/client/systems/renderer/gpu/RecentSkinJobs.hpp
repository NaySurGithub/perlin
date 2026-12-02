#pragma once
#include <array>
#include <cstdint>
#include <cstddef>
#include <limits>

namespace perlin::gpu {
    // Bounded per-model MRU of exact matches. No hashing of all bone matrices,
    // no approximate pose matching and no cross-frame GPU buffer references.
    struct RecentSkinJobs {
        static constexpr uint32_t missing = std::numeric_limits<uint32_t>::max();
        uint64_t frame = 0;
        std::array<uint32_t, 4> jobs{missing, missing, missing, missing};
        void Reset(uint64_t now) {
            if (frame != now) { frame = now; jobs.fill(missing); }
        }
        void Touch(uint32_t job) {
            for (size_t i = 0; i < jobs.size(); ++i) {
                if (jobs[i] == job) {
                    for (; i > 0; --i) jobs[i] = jobs[i - 1];
                    jobs[0] = job;
                    return;
                }
            }
            for (size_t i = jobs.size() - 1; i > 0; --i) jobs[i] = jobs[i - 1];
            jobs[0] = job;
        }
        template<class Equal>
        uint32_t Find(size_t count, Equal equal) {
            for (uint32_t job : jobs)
                if (job < count && equal(job)) { Touch(job); return job; }
            return missing;
        }
    };

    // A long sustained period of low usage is required to resize down, avoiding
    // churn on normal fluctuations. Never shrink while an allocation is needed.
    inline bool BufferShrinkDue(uint64_t capacity, uint64_t used, uint64_t wanted,
                                    uint64_t minimum, uint32_t& lowFrames) {
        if (wanted > capacity || capacity <= minimum || used > capacity / 4) {
            lowFrames = 0;
            return false;
        }
        if (++lowFrames < 240) return false;
        lowFrames = 0;
        return true;
    }
}
