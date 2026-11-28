// timer.hpp - nanosecond clock on top of the TSC (rdtsc), calibrated against steady_clock.
//
// Why the TSC: reading it costs about 20 cycles, needs no system call and resolves below 1 ns.
// It relies on an "invariant TSC" (constant rate across P-states, in sync across cores), which
// every recent x86 CPU has. On other architectures the clock falls back to steady_clock.
#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <thread>

#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__)
  #include <x86intrin.h>
  #define TL_HAS_TSC 1
#else
  #define TL_HAS_TSC 0
#endif

namespace tl {

inline uint64_t steady_ns() {
    return (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

// Tell the CPU this is a spin-wait loop (PAUSE on x86, nothing elsewhere).
inline void cpu_relax() {
#if TL_HAS_TSC
    _mm_pause();
#endif
}

class TscClock {
public:
    // Measure how many TSC ticks fit in a known steady_clock interval.
    // The rate is the median of several short windows: a single window would be skewed if the
    // thread were descheduled between reading the two clocks.
    void calibrate(std::chrono::milliseconds window = std::chrono::milliseconds(200)) {
#if TL_HAS_TSC
        constexpr int kRounds = 5;
        double rate[kRounds];
        for (double& r : rate) {
            const uint64_t t0 = steady_ns(), c0 = __rdtsc();
            std::this_thread::sleep_for(window / kRounds);
            const uint64_t t1 = steady_ns(), c1 = __rdtsc();
            r = double(t1 - t0) / double(c1 - c0);
            base_ns_ = t1;
            base_tick_ = c1;
        }
        std::sort(rate, rate + kRounds);
        ns_per_tick_ = rate[kRounds / 2];
#else
        (void)window;
#endif
    }

    // Raw ticks: the cheapest read, for the hot path.
    inline uint64_t ticks() const {
#if TL_HAS_TSC
        return __rdtsc();
#else
        return steady_ns();
#endif
    }

    inline uint64_t ticks_to_ns(uint64_t t) const {
#if TL_HAS_TSC
        return base_ns_ + (uint64_t)((double)(int64_t)(t - base_tick_) * ns_per_tick_);
#else
        return t;
#endif
    }

    inline uint64_t now_ns() const { return ticks_to_ns(ticks()); }

    double ghz() const { return 1.0 / ns_per_tick_; }

private:
    double ns_per_tick_ = 1.0;
    uint64_t base_tick_ = 0;
    uint64_t base_ns_ = 0;
};

// Busy-wait until deadline_ns. The open-loop scheduler needs this: sleep_for() is far too
// coarse (1 to 15 ms on Windows) for a request every few hundred microseconds.
inline void spin_until(const TscClock& clk, uint64_t deadline_ns) {
    while (clk.now_ns() < deadline_ns) cpu_relax();
}

}  // namespace tl
