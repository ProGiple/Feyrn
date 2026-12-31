#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdlib>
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

/// Runs `fn(size_t index)` across `[0, count)` using up to `effectiveThreadCount()` threads.
/// On 1-core machines (or when `count < minParallelCount`) it executes sequentially on the
/// calling thread with zero thread creation or synchronization overhead.
template <typename Fn>
inline void parallelFor(size_t count, Fn&& fn, size_t minParallelCount = 4) {
    if (count == 0) return;
    const size_t threads = std::min(effectiveThreadCount(), count);
    if (threads <= 1 || count < minParallelCount) {
        for (size_t i = 0; i < count; ++i) {
            fn(i);
        }
        return;
    }

    std::atomic<size_t> next{0};
    auto worker = [&]() {
        while (true) {
            const size_t idx = next.fetch_add(1, std::memory_order_relaxed);
            if (idx >= count) break;
            fn(idx);
        }
    };

    std::vector<std::thread> pool;
    pool.reserve(threads - 1);
    for (size_t t = 1; t < threads; ++t) {
        pool.emplace_back(worker);
    }
    worker();
    for (auto& th : pool) {
        th.join();
    }
}

} // namespace feyrn::core
