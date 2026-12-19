#pragma once
#include <atomic>
#include <shared_mutex>
#include <thread>

namespace perlin {
    // A reader/writer mutex that lets a waiting writer in ahead of new readers.
    //
    // std::shared_mutex makes no fairness promise, and the pthread rwlock behind it on Linux and
    // Android prefers readers: with mesh workers and the render thread reading the level back to back,
    // a chunk or block write could wait indefinitely. Here a writer announces itself first; new readers
    // hold back until it has been through, while readers already inside finish normally.
    class FairSharedMutex {
    public:
        void lock() {
            waitingWriters.fetch_add(1, std::memory_order_acq_rel);
            inner.lock();
            waitingWriters.fetch_sub(1, std::memory_order_acq_rel);
        }
        bool try_lock() {
            return inner.try_lock();
        }
        void unlock() {
            inner.unlock();
        }

        void lock_shared() {
            while (waitingWriters.load(std::memory_order_acquire) != 0)
                std::this_thread::yield();
            inner.lock_shared();
        }
        bool try_lock_shared() {
            if (waitingWriters.load(std::memory_order_acquire) != 0)
                return false;
            return inner.try_lock_shared();
        }
        void unlock_shared() {
            inner.unlock_shared();
        }

    private:
        std::shared_mutex inner;
        std::atomic<int> waitingWriters{0};
    };
}
