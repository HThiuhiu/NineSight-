// test_core.cpp - unit tests for the C++ building blocks.
//   HdrHistogram: percentiles against the exact ones (full sort of the samples); the relative
//                 error must stay within 0.1% (3 significant digits) from 1 us to 10 s.
//   SpscRing:     FIFO order, the non-blocking "full" path, and a two-thread run.
//   TscClock:     never goes backwards and agrees with steady_clock.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <random>
#include <thread>
#include <vector>

#include "../common/hdr_histogram.hpp"
#include "../common/spsc_ring.hpp"
#include "../common/timer.hpp"

using tl::HdrHistogram;

static int failures = 0;
#define CHECK(cond, ...)                                     \
    do {                                                     \
        if (!(cond)) { std::printf("FAIL: " __VA_ARGS__); std::printf("\n"); ++failures; } \
    } while (0)

static void test_percentiles_lognormal() {
    std::mt19937_64 rng(7);
    std::lognormal_distribution<double> d(std::log(200000.0), 2.0);  // median 200 us, very long tail
    std::vector<int64_t> v;
    HdrHistogram h;
    for (int i = 0; i < 1000000; ++i) {
        int64_t x = std::min<int64_t>((int64_t)d(rng) + 1, 10LL * 1000000000);
        v.push_back(x);
        h.record(x);
    }
    std::sort(v.begin(), v.end());
    for (double p : {50.0, 90.0, 99.0, 99.9, 99.99, 99.999}) {
        size_t rank = (size_t)std::ceil(p / 100.0 * v.size()) - 1;
        double exact = (double)v[rank];
        double got = (double)h.value_at_percentile(p);
        double rel = std::fabs(got - exact) / exact;
        CHECK(rel <= 1e-3, "p%g exact=%.0f hdr=%.0f rel=%.5f", p, exact, got, rel);
    }
    CHECK(h.total() == (int64_t)v.size(), "total count mismatch");
    CHECK(h.max() == v.back(), "max mismatch");
}

static void test_corrected_recording() {
    // One 100 ms sample with a 1 ms expected interval adds 99 samples: 99 ms, 98 ms, ..., 1 ms.
    HdrHistogram h;
    h.record_corrected(100000000, 1000000);
    CHECK(h.total() == 100, "corrected total = %lld, want 100", (long long)h.total());
    double p50 = (double)h.value_at_percentile(50);
    CHECK(std::fabs(p50 - 50e6) / 50e6 < 2e-3, "corrected p50 = %.0f, want ~50ms", p50);
}

static void test_merge() {
    HdrHistogram a, b;
    for (int i = 1; i <= 1000; ++i) (i % 2 ? a : b).record(i * 1000);
    a.merge(b);
    CHECK(a.total() == 1000, "merged total");
    CHECK(std::fabs((double)a.value_at_percentile(50) - 500000) / 500000 < 1e-3, "merged p50");
}

static void test_spsc_ring() {
    tl::SpscRing<int> r(4);
    int x;
    CHECK(!r.pop(x), "empty pop");
    for (int i = 0; i < 4; ++i) CHECK(r.push(i), "push %d", i);
    CHECK(!r.push(99), "push on full ring must fail (non-blocking)");
    CHECK(r.size_approx() == 4, "size of a full ring");
    for (int i = 0; i < 4; ++i) CHECK(r.pop(x) && x == i, "FIFO order at %d", i);
    CHECK(r.size_approx() == 0, "size of an empty ring");
}

static void test_spsc_ring_two_threads() {
    // One producer and one consumer on a small ring, so both the "full" and the "empty" path
    // are taken many times. Every value must come out exactly once and in order.
    const uint64_t kItems = 2000000;
    tl::SpscRing<uint64_t> r(256);
    std::atomic<bool> ok{true};
    std::thread consumer([&] {
        uint64_t expect = 0, v = 0;
        while (expect < kItems) {
            if (!r.pop(v)) { std::this_thread::yield(); continue; }
            if (v != expect) { ok.store(false); return; }
            ++expect;
        }
    });
    for (uint64_t i = 0; i < kItems && ok.load(std::memory_order_relaxed);) {
        if (r.push(i)) ++i;
        else std::this_thread::yield();
    }
    consumer.join();
    CHECK(ok.load(), "two threads: a value was lost, repeated or out of order");
    uint64_t left;
    CHECK(!r.pop(left), "two threads: ring must be empty at the end");
}

static void test_tsc_clock() {
    tl::TscClock clk;
    clk.calibrate();
    uint64_t prev = clk.now_ns();
    bool monotonic = true;
    for (int i = 0; i < 1000000; ++i) {
        uint64_t t = clk.now_ns();
        if (t < prev) monotonic = false;
        prev = t;
    }
    CHECK(monotonic, "clock went backwards");

    // Time a 100 ms sleep with both clocks. Best of three tries: the thread can be descheduled
    // between the two clock reads on a busy machine.
    double best = 1.0;
    for (int attempt = 0; attempt < 3; ++attempt) {
        const uint64_t s0 = tl::steady_ns(), t0 = clk.now_ns();
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        const uint64_t s1 = tl::steady_ns(), t1 = clk.now_ns();
        const double ref = (double)(s1 - s0);
        best = std::min(best, std::fabs((double)(t1 - t0) - ref) / ref);
    }
    CHECK(best < 0.01, "clock disagrees with steady_clock by %.3f%%", best * 100);
}

int main() {
    test_percentiles_lognormal();
    test_corrected_recording();
    test_merge();
    test_spsc_ring();
    test_spsc_ring_two_threads();
    test_tsc_clock();
    std::printf(failures ? "%d test(s) FAILED\n" : "all C++ tests passed\n", failures);
    return failures ? 1 : 0;
}
