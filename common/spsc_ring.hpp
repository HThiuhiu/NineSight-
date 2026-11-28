// spsc_ring.hpp - lock-free single-producer / single-consumer ring buffer.
//
// It joins the threads of the open-loop harness (scheduler -> sender -> receiver) without a
// mutex. Memory is allocated once, in the constructor; push() and pop() never allocate.
// push() never blocks: on a full ring it returns false and the caller decides what to do
// (the scheduler counts a "dropped" send and keeps to its schedule).
//
// Exactly one thread may call push() and exactly one thread may call pop().
#pragma once

#include <atomic>
#include <cassert>
#include <cstddef>
#include <vector>

namespace tl {

template <typename T>
class SpscRing {
public:
    explicit SpscRing(size_t capacity_pow2) : mask_(capacity_pow2 - 1), buf_(capacity_pow2) {
        assert(capacity_pow2 > 0 && (capacity_pow2 & mask_) == 0 && "capacity must be a power of two");
    }

    bool push(const T& v) {
        size_t h = head_.load(std::memory_order_relaxed);
        if (h - tail_cache_ > mask_) {  // looks full: re-read the real tail
            tail_cache_ = tail_.load(std::memory_order_acquire);
            if (h - tail_cache_ > mask_) return false;
        }
        buf_[h & mask_] = v;
        head_.store(h + 1, std::memory_order_release);  // publishes the slot to the consumer
        return true;
    }

    bool pop(T& out) {
        size_t t = tail_.load(std::memory_order_relaxed);
        if (t == head_cache_) {  // looks empty: re-read the real head
            head_cache_ = head_.load(std::memory_order_acquire);
            if (t == head_cache_) return false;
        }
        out = buf_[t & mask_];
        tail_.store(t + 1, std::memory_order_release);  // frees the slot for the producer
        return true;
    }

    // Approximate when called from a third thread. The tail is read first: the head can only
    // grow afterwards, so the result never wraps below zero.
    size_t size_approx() const {
        const size_t t = tail_.load(std::memory_order_acquire);
        return head_.load(std::memory_order_acquire) - t;
    }

private:
    const size_t mask_;
    std::vector<T> buf_;
    // The producer's and the consumer's fields sit on separate cache lines (no false sharing).
    alignas(64) std::atomic<size_t> head_{0};
    alignas(64) size_t tail_cache_ = 0;  // producer only
    alignas(64) std::atomic<size_t> tail_{0};
    alignas(64) size_t head_cache_ = 0;  // consumer only
};

}  // namespace tl
