#pragma once
#include <atomic>
#include <algorithm>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <deque>
#include <queue>
#include "util/RenderWorkerBudget.hpp"
#include "util/Platform.hpp"
#include <thread>
#include <span>
#include <vector>

#if defined(_WIN32)
extern "C" {
__declspec(dllimport) void* __stdcall GetCurrentThread(void);
__declspec(dllimport) int __stdcall SetThreadPriority(void*, int);
}
#elif defined(__linux__) || defined(__ANDROID__)
#include <pthread.h>
#include <sched.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <fstream>
#include <string>
#elif defined(__APPLE__)
#include <pthread.h>
#include <pthread/qos.h>
#endif

namespace perlin {
    inline void LowerThreadPriority() {
#if defined(_WIN32)
        SetThreadPriority(GetCurrentThread(), -2);
#elif defined(__linux__) || defined(__ANDROID__)
        setpriority(PRIO_PROCESS, static_cast<id_t>(syscall(SYS_gettid)), 5);
#elif defined(__APPLE__)
        pthread_set_qos_class_self_np(QOS_CLASS_UTILITY, 0);
#endif
    }

    // Android phones mix core types (efficiency, mid, prime). A busy background pool is kept on the mid
    // and big cores, where a chunk mesh takes a fraction of the time it does on an efficiency core, and
    // off a lone prime core when there are other big cores, so the game thread keeps that one. No effect
    // on a single-type CPU or elsewhere.
    inline void PreferPerformanceCores() {
#if defined(__ANDROID__)
        struct Choice {
            cpu_set_t set;
            int count = 0;
        };
        static const Choice choice = [] {
            Choice c;
            CPU_ZERO(&c.set);
            const long cpus = sysconf(_SC_NPROCESSORS_CONF);
            std::vector<long> freq;
            for (long i = 0; i < cpus && i < CPU_SETSIZE; i++) {
                std::ifstream in("/sys/devices/system/cpu/cpu" + std::to_string(i) + "/cpufreq/cpuinfo_max_freq");
                long khz = 0;
                in >> khz;
                freq.push_back(in ? khz : 0);
            }
            long lowest = 0, highest = 0;
            for (long f : freq)
                if (f > 0) {
                    lowest = lowest ? std::min(lowest, f) : f;
                    highest = std::max(highest, f);
                }
            if (!lowest || lowest == highest)
                return c;
            int big = 0, prime = 0;
            for (long f : freq) {
                big += f > lowest;
                prime += f == highest;
            }
            const bool skipPrime = prime == 1 && big >= 3;
            for (size_t i = 0; i < freq.size(); i++)
                if (freq[i] > lowest && !(skipPrime && freq[i] == highest)) {
                    CPU_SET(static_cast<int>(i), &c.set);
                    c.count++;
                }
            return c;
        }();
        if (choice.count >= 2)
            sched_setaffinity(0, sizeof(choice.set), &choice.set);
#endif
    }

    inline void NameThisThread(const char* name) {
#if defined(__linux__) || defined(__ANDROID__)
        char shortName[16] = {};
        for (int i = 0; i < 15 && name[i]; i++)
            shortName[i] = name[i];
        pthread_setname_np(pthread_self(), shortName);
#elif defined(__APPLE__)
        pthread_setname_np(name);
#else
        (void)name;
#endif
    }

    inline unsigned HardwareThreads() {
#ifdef __EMSCRIPTEN__
        return std::clamp(std::thread::hardware_concurrency(), 1u, 4u);
#elif defined(__linux__) || defined(__ANDROID__)
        cpu_set_t allowed;
        CPU_ZERO(&allowed);
        if (sched_getaffinity(0, sizeof(allowed), &allowed) == 0) {
            const unsigned count = static_cast<unsigned>(CPU_COUNT(&allowed));
            if (count) return count;
        }
        return std::max(1u, std::thread::hardware_concurrency());
#else
        return std::max(1u, std::thread::hardware_concurrency());
#endif
    }

#ifdef __ANDROID__
    RenderWorkerBudget DefaultRenderWorkers();
#else
    inline RenderWorkerBudget DefaultRenderWorkers() {
#ifdef PERLIN_MOBILE
        constexpr bool mobile = true;
#else
        constexpr bool mobile = false;
#endif
#ifdef __EMSCRIPTEN__
        constexpr bool browser = true;
#else
        constexpr bool browser = false;
#endif
        return ChooseRenderWorkers(HardwareThreads(), mobile, browser);
    }
#endif
    inline unsigned BackgroundThreads() { return DefaultRenderWorkers().assets; }

    class ThreadPool {
    public:
        explicit ThreadPool(size_t count, bool background = false, const char* name = "perlin-pool",
                            bool performanceCores = false)
            : background(background), performanceCores(performanceCores), name(name) {
            for (size_t i = 0; i < count; ++i)
                workers.emplace_back([this] { Run(); });
        }

        ~ThreadPool() { Stop(); }

        void Submit(std::function<void()> job, bool urgent = false) {
            {
                std::lock_guard<std::mutex> lock(mutex);
                (urgent ? urgentJobs : jobs).push_back(std::move(job));
            }
            cv.notify_one();
        }

        struct Job { std::function<void()> work; bool urgent = false; };
        void SubmitBatch(std::span<Job> batch) {
            if (batch.empty()) return;
            const size_t wake = std::min(batch.size(), workers.size());
            {
                std::lock_guard<std::mutex> lock(mutex);
                for (auto& job : batch)
                    (job.urgent ? urgentJobs : jobs).push_back(std::move(job.work));
            }
            for (size_t i = 0; i < wake; ++i) cv.notify_one();
        }

        size_t Size() const { return workers.size(); }

        void ParallelFor(size_t count, const std::function<void(size_t)>& body) {
            if (count == 0)
                return;
            // A job on this very pool must not wait for queued helpers while
            // every worker could be occupied by the same nested operation.
            if (count == 1 || workers.empty() || currentPool == this) {
                for (size_t i = 0; i < count; i++)
                    body(i);
                return;
            }
            struct Shared {
                std::atomic<size_t> next{0};
                size_t finished = 0;
                std::mutex m;
                std::condition_variable cv;
            };
            auto shared = std::make_shared<Shared>();
            const size_t helpers = std::min(workers.size(), count - 1);
            const size_t grain = ParallelWorkGrain(count, helpers + 1);
            // Count ranges, not elements. The final range may be short.
            const size_t ranges = count / grain + (count % grain != 0);
            const auto drain = [shared, count, grain, ranges, &body] {
                for (size_t n = shared->next.fetch_add(1, std::memory_order_relaxed); n < ranges;
                     n = shared->next.fetch_add(1, std::memory_order_relaxed)) {
                    const size_t first = n * grain;
                    const size_t end = first + std::min(grain, count - first);
                    for (size_t i = first; i < end; ++i) body(i);
                }
            };
            std::vector<Job> batch;
            batch.reserve(helpers);
            for (size_t h = 0; h < helpers; h++)
                batch.push_back({[shared, drain, helpers] {
                    drain();
                    bool done;
                    {
                        std::lock_guard<std::mutex> lock(shared->m);
                        done = ++shared->finished == helpers;
                    }
                    if (done) shared->cv.notify_one();
                }, false});
            SubmitBatch(batch);
            drain();
            std::unique_lock<std::mutex> lock(shared->m);
            shared->cv.wait(lock, [&] { return shared->finished == helpers; });
        }

        void Stop() {
            {
                std::lock_guard<std::mutex> lock(mutex);
                stopping = true;
            }
            cv.notify_all();
            for (auto& t : workers)
                if (t.joinable())
                    t.join();
            workers.clear();
        }

    private:
        void Run() {
            if (background)
                LowerThreadPriority();
            if (performanceCores)
                PreferPerformanceCores();
            NameThisThread(name);
            currentPool = this;
            unsigned urgentBurst = 0;
            for (;;) {
                std::function<void()> job;
                {
                    std::unique_lock<std::mutex> lock(mutex);
                    cv.wait(lock, [&] { return stopping || !urgentJobs.empty() || !jobs.empty(); });
                    if (stopping && jobs.empty() && urgentJobs.empty())
                        return;
                    // Prefer near/edited chunks but don't starve ordinary work.
                    const bool urgent = !urgentJobs.empty() && (jobs.empty() || urgentBurst < 4);
                    auto& queue = urgent ? urgentJobs : jobs;
                    job = std::move(queue.front());
                    queue.pop_front();
                    urgentBurst = urgent ? urgentBurst + 1 : 0;
                }
                job();
            }
        }

        std::vector<std::thread> workers;
        inline static thread_local ThreadPool* currentPool = nullptr;
        std::deque<std::function<void()>> jobs, urgentJobs;
        std::mutex mutex;
        std::condition_variable cv;
        bool stopping = false;
        bool background = false;
        bool performanceCores = false;
        const char* name;
    };
}
