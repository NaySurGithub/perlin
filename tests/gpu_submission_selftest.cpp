#include "client/systems/renderer/gpu/GpuCore.hpp"
#include "client/systems/renderer/gpu/SubmissionPlanning.hpp"
#include <array>
#include <cstdio>
#include <random>
#include <vector>

using namespace perlin::gpu;
using namespace conduit;
namespace {
    int failures = 0;
    void Check(bool ok, const char* label) {
        std::printf("%s %s\n", ok ? "ok  " : "FAIL", label);
        failures += !ok;
    }

    void Planner() {
        std::mt19937 rng(12345);
        bool dirtyOk = true, lookupOk = true;
        for (size_t trial = 0; trial < 10000; ++trial) {
            std::vector<uint32_t> from(rng() % 257), to(rng() % 257);
            for (auto& x : from) x = rng() % 4;
            for (auto& x : to) x = rng() % 4;
            auto copy = from;
            copy.resize(to.size(), 0);
            size_t last = 0;
            submission::DirtySpans(std::span<const uint32_t>(to), std::span<const uint32_t>(from), rng() % 17,
                [&](size_t first, size_t count) {
                    dirtyOk &= first >= last && count && first + count <= to.size();
                    std::copy_n(to.begin() + first, count, copy.begin() + first);
                    last = first + count;
                });
            dirtyOk &= copy == to;
            struct Batch { uint64_t begin, end; };
            std::vector<Batch> batches;
            uint64_t end = 0;
            for (unsigned i = 0; i < 20; ++i) {
                const uint64_t begin = end + rng() % 17;
                end = begin + 1 + rng() % 91;
                batches.push_back({begin, end});
            }
            for (unsigned i = 0; i < 32; ++i) {
                const uint64_t at = rng() % (end + 5);
                size_t ref = batches.size();
                for (size_t b = 0; b < batches.size(); ++b)
                    if (at >= batches[b].begin && at < batches[b].end) ref = b;
                lookupOk &= ref == submission::FindStagingBatch(std::span<const Batch>(batches), at);
            }
        }
        Check(dirtyOk, "10000 randomized cave visibility updates reconstruct the new mirror");
        Check(lookupOk, "320000 staging batch lookups agree with linear reference");
        submission::CopyRange a{{1}, {2}, 8, 12, 4};
        Check(submission::MergeCopy(a, {{1}, {2}, 12, 16, 8}) && a.bytes == 12,
              "contiguous source and destination ranges merge");
        Check(!submission::MergeCopy(a, {{1}, {2}, 8, 24, 8}) && a.bytes == 12,
              "overlapping writes cannot merge");
        Check(!submission::MergeCopy(a, {{1}, {3}, 20, 24, 8}), "different staging buffers cannot merge");
        Check(submission::DrawBound(63, 128) == 63 && submission::CountFits(63, 128, 64) &&
              !submission::CountFits(65, 128, 64) && !submission::CountFits(65, 64, 128),
              "counted draw bound respects actual record count and hardware limit");
        indexed_draw_range draw{{1}, 0, 3};
        Check(merge_indexed_draw_ranges(draw, {{1}, 60, 4}, 7) && draw.count == 7 &&
              !merge_indexed_draw_ranges(draw, {{1}, 140, 1}, 7), "indirect merge preserves hardware limit");
    }

    bool Transfers(bool async) {
        // Minimal valid shader pack (no shader code): exercises the real Gpu class on the null device.
        const std::array<uint8_t, 22> pack{0x43, 0x44, 0x53, 0x48, 1, 0, 0, 0, 6};
        Gpu gpu;
        GpuSettings s;
        s.api = api::none; s.offscreen = true; s.width = 16; s.height = 16;
        s.asyncFreshUploads = async; s.parallelUploads = async;
        std::string error;
        if (!gpu.Init(s, pack, &error)) { std::printf("null device: %s\n", error.c_str()); return false; }
        Check(gpu.Settings().asyncFreshUploads == async, "requested upload path selected");
        constexpr size_t bytes = 512u << 10;
        const auto make = [&](bool fresh) {
            buffer_desc d;
            d.size = bytes; d.usage = buffer_usage::vertex | buffer_usage::copy_dst | buffer_usage::copy_src;
            d.memory = memory_class::gpu_only;
            auto b = gpu.Dev().create_buffer(d);
            if (fresh) gpu.MarkFreshBuffer(b);
            return b;
        };
        std::mt19937 rng(56789);
        std::vector<uint8_t> expected(bytes), other(bytes);
        for (auto& b : expected) b = static_cast<uint8_t>(rng());
        for (auto& b : other) b = static_cast<uint8_t>(rng());
        bool ok = true;
        // Rotate the frame slots repeatedly; exercise fresh, overlapping, small and live writes.
        auto live = make(false);
        for (unsigned frame = 0; frame < 6; ++frame) {
            gpu.BeginFrame();
            auto a = make(true), overlap = make(true), small = make(true);
            ok &= bool(a) && bool(overlap) && bool(small) && bool(live);
            constexpr size_t part = 16u << 10;
            for (size_t at = 0; at < bytes; at += part)
                gpu.WriteBuffer(a, state::vertex_buffer, at, expected.data() + at, part);
            gpu.WriteBuffer(overlap, state::vertex_buffer, 0, expected.data(), bytes);
            // An overlapping write must not be reordered by the copy-queue planner.
            gpu.WriteBuffer(overlap, state::vertex_buffer, 0, other.data(), part);
            gpu.WriteBuffer(live, state::vertex_buffer, 0, other.data(), bytes);
            gpu.WriteBuffer(small, state::vertex_buffer, 0, expected.data(), part);
            const auto before = gpu.Dev().stats().submits;
            auto* list = gpu.Dev().acquire_command_list(queue_type::graphics);
            gpu.Flush(*list);
            const auto after = gpu.Dev().stats().submits;
            ok &= after - before == (async ? 2 : 0);
            // The small write may share the eligible transfer batch, but overlap/live stay serial.
            gpu.FlushRings();
            gpu.Dev().submit(queue_type::graphics, list);
            const std::array<Gpu::BufferSource, 4> sources{{{a, state::vertex_buffer, bytes},
                {overlap, state::vertex_buffer, bytes}, {live, state::vertex_buffer, bytes},
                {small, state::vertex_buffer, part}}};
            const auto read = gpu.ReadBuffers(sources);
            auto wantOverlap = expected;
            std::copy_n(other.begin(), part, wantOverlap.begin());
            ok &= read.size() == 4 && read[0] == expected && read[1] == wantOverlap && read[2] == other &&
                  read[3] == std::vector<uint8_t>(expected.begin(), expected.begin() + part);
            for (auto b : {a, overlap, small}) { gpu.ForgetBuffer(b); gpu.Dev().destroy(b); }
            gpu.EndFrame();
        }
        // A skipped frame keeps pending staged writes valid across ring reuse.
        gpu.BeginFrame();
        gpu.WriteBuffer(live, state::vertex_buffer, 0, expected.data(), bytes);
        gpu.EndFrame();
        gpu.BeginFrame();
        const std::array<Gpu::BufferSource, 1> sources{{{live, state::vertex_buffer, bytes}}};
        const auto read = gpu.ReadBuffers(sources);
        ok &= read[0] == expected;
        gpu.EndFrame();
        gpu.ForgetBuffer(live); gpu.Dev().destroy(live);
        // Conflicting transitions on the same texture must retain ordering.
        gpu.BeginFrame();
        texture_desc td;
        td.width = td.height = 4; td.format = format::rgba8_unorm;
        td.usage = texture_usage::color_target | texture_usage::sampled;
        auto t = gpu.Dev().create_texture(td);
        auto* list = gpu.Dev().acquire_command_list(queue_type::graphics);
        const std::array<Gpu::TextureTransition, 4> transitions{{{t, state::color_target},
            {t, state::color_target}, {t, state::shader_read}, {t, state::color_target}}};
        gpu.TransitionBatch(*list, transitions);
        ok &= gpu.StateOf(t) == state::color_target;
        gpu.Dev().submit(queue_type::graphics, list);
        gpu.ForgetTexture(t); gpu.Dev().destroy(t);
        gpu.EndFrame();
        gpu.Shutdown();
        return ok;
    }
}

int main() {
    Planner();
    Check(Transfers(false), "graphics staging, ordered overlapping writes, skipped frames and texture states");
    Check(Transfers(true), "dedicated copy queue staging and GPU-side acquisition across recycled frame slots");
    return failures ? 1 : 0;
}
