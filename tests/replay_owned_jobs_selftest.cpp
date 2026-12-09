#include "client/systems/replay/OwnedJobs.hpp"
#include <cstdio>
struct Result {
    uint64_t ticket;
    bool done, success;
    std::string message, output;
};
using Jobs = perlin::replay::OwnedJobs<int, Result>;
#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        if (!(x)) {                                                                                          \
            std::fprintf(stderr, "FAIL %d: %s\n", __LINE__, #x);                                             \
            return 1;                                                                                        \
        }                                                                                                    \
    } while (0)
int main() {
    Jobs jobs;
    auto a = jobs.Submit("a", 1), b = jobs.Submit("b", 2);
    CHECK(a && b && a != b);
    CHECK(!jobs.Get("b", a));
    CHECK(jobs.Cancel("b", a) == Jobs::CancelResult::NotFound);
    CHECK(jobs.Cancel("a", a) == Jobs::CancelResult::Cancelled);
    CHECK(jobs.Get("a", a)->done && !jobs.Get("a", a)->success);
    auto run = jobs.Take();
    CHECK(run && run->first == b && run->second == 2);
    CHECK(jobs.Cancel("b", b) == Jobs::CancelResult::RunningOrDone);
    jobs.Complete(b, {b, true, true, "ok", "clip"});
    CHECK(jobs.Get("b", b)->success);
    for (int i = 0; i < 32; ++i)
        CHECK(jobs.Submit("a", i));
    CHECK(!jobs.Submit("a", 99));
    for (int i = 0; i < 32; ++i)
        CHECK(jobs.Submit("b", i));
    CHECK(!jobs.Submit("c", 0));
    run = jobs.Take();
    CHECK(run);
    jobs.Drop("a");
    jobs.Complete(run->first, {run->first, true, true, "late", ""});
    CHECK(jobs.List("a").empty());
    jobs.Drop("b");
    CHECK(!jobs.Take());
    CHECK(jobs.Submit("a", 0) > b);
    std::puts("Owned replay jobs: isolation, cancellation, limits and unload passed");
}
