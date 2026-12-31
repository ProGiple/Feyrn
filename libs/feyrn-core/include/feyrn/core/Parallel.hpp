#pragma once

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdlib>
#include <exception>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace feyrn::core {

/// Returns the effective worker thread count for parallel compilation stages.
/// Honors `FEYRN_THREADS` when set; falls back to `hardware_concurrency()` (minimum 1).
inline size_t effectiveThreadCount() noexcept {
    if (const char* env = std::getenv("FEYRN_THREADS"); env && *env) {
        const long v = std::strtol(env, nullptr, 10);
        if (v >= 1 && v <= 64) return static_cast<size_t>(v);
    }
    const unsigned hw = std::thread::hardware_concurrency();
    return hw > 0 ? static_cast<size_t>(hw) : 1u;
}

namespace detail {

class PersistentThreadPool {
public:
    static PersistentThreadPool& instance() {
        static PersistentThreadPool pool;
        return pool;
    }

    size_t maxWorkers() const noexcept { return workers_.size(); }

    void dispatch(size_t workerCount, std::function<void()> task) {
        const size_t useWorkers = std::min(workerCount, workers_.size());
        std::exception_ptr firstErr;
        std::mutex errMutex;
        std::function<void()> runTask = [&]() {
            try {
                task();
            } catch (...) {
                std::lock_guard<std::mutex> lock(errMutex);
                if (!firstErr) firstErr = std::current_exception();
            }
        };

        {
            std::lock_guard<std::mutex> lock(mtx_);
            currentTask_ = &runTask;
            activeWorkersTarget_ = useWorkers;
            workersRemaining_ = useWorkers;
            ++generation_;
        }
        cvWork_.notify_all();

        // Calling thread participates as a worker.
        runTask();

        {
            std::unique_lock<std::mutex> lock(mtx_);
            cvDone_.wait(lock, [&]() { return workersRemaining_ == 0; });
            currentTask_ = nullptr;
            activeWorkersTarget_ = 0;
        }

        if (firstErr) {
            std::rethrow_exception(firstErr);
        }
    }

    ~PersistentThreadPool() {
        {
            std::lock_guard<std::mutex> lock(mtx_);
            stopping_ = true;
            ++generation_;
        }
        cvWork_.notify_all();
        for (auto& th : workers_) {
            if (th.joinable()) th.join();
        }
    }

private:
    PersistentThreadPool() {
        const unsigned hw = std::thread::hardware_concurrency();
        const size_t extra = hw > 1 ? static_cast<size_t>(hw - 1) : 0u;
        workers_.reserve(extra);
        for (size_t i = 0; i < extra; ++i) {
            workers_.emplace_back([this, i]() { workerLoop(i); });
        }
    }

    void workerLoop(size_t workerIdx) {
        uint64_t seenGen = 0;
        while (true) {
            std::function<void()>* task = nullptr;
            bool participate = false;
            {
                std::unique_lock<std::mutex> lock(mtx_);
                cvWork_.wait(lock, [&]() { return stopping_ || generation_ != seenGen; });
                if (stopping_) return;
                seenGen = generation_;
                if (workerIdx < activeWorkersTarget_ && currentTask_ != nullptr) {
                    task = currentTask_;
                    participate = true;
                }
            }
            if (participate) {
                (*task)();
                std::lock_guard<std::mutex> lock(mtx_);
                if (--workersRemaining_ == 0) {
                    cvDone_.notify_one();
                }
            }
        }
    }

    std::vector<std::thread> workers_;
    std::mutex mtx_;
    std::condition_variable cvWork_;
    std::condition_variable cvDone_;
    std::function<void()>* currentTask_ = nullptr;
    size_t activeWorkersTarget_ = 0;
    size_t workersRemaining_ = 0;
    uint64_t generation_ = 0;
    bool stopping_ = false;
};

} // namespace detail

/// Runs `fn(size_t index)` across `[0, count)` using a persistent chunked thread pool
/// capped at `effectiveThreadCount()` threads.
/// On 1-core machines, `FEYRN_THREADS=1`, nested calls, or small ranges (`count < minParallelCount`),
/// it executes sequentially on the calling thread with zero pool initialization or sync overhead.
template <typename Fn>
inline void parallelFor(size_t count, Fn&& fn, size_t minParallelCount = 4) {
    if (count == 0) return;
    static thread_local bool inParallelFor = false;
    const size_t threads = std::min(effectiveThreadCount(), count);
    if (inParallelFor || threads <= 1 || count < minParallelCount) {
        for (size_t i = 0; i < count; ++i) {
            fn(i);
        }
        return;
    }

    auto& pool = detail::PersistentThreadPool::instance();
    const size_t availWorkers = std::min(threads - 1, pool.maxWorkers());
    if (availWorkers == 0) {
        for (size_t i = 0; i < count; ++i) {
            fn(i);
        }
        return;
    }

    const size_t totalParticipants = availWorkers + 1;
    const size_t chunkSize = std::max<size_t>(1, count / (totalParticipants * 4));
    std::atomic<size_t> next{0};

    std::function<void()> runChunks = [&]() {
        const bool prev = inParallelFor;
        inParallelFor = true;
        struct ResetGuard {
            bool& flag;
            bool val;
            ~ResetGuard() { flag = val; }
        } guard{inParallelFor, prev};

        while (true) {
            const size_t start = next.fetch_add(chunkSize, std::memory_order_relaxed);
            if (start >= count) break;
            const size_t end = std::min(start + chunkSize, count);
            for (size_t i = start; i < end; ++i) {
                fn(i);
            }
        }
    };

    pool.dispatch(availWorkers, std::ref(runChunks));
}

} // namespace feyrn::core
