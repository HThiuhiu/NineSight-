// dummy_server.cpp - the system under test.
//
// A minimal HTTP/1.1 server that only answers GET /ping (keep-alive + pipelining) and can
// inject two kinds of stall:
//
//   --stall-mode request  (default): each request has probability --stall-prob (0.01) of
//        being delayed by U[--stall-min-ms, --stall-max-ms] = U[100, 500] ms. Every other
//        request is "busy" for --service-us microseconds (busy-spin, under 1 ms).
//
//   --stall-mode none   : no stall. Measures the latency floor of the harness + loopback.
//
//   --stall-mode global : a stop-the-world pause, like a garbage collector. A background
//        thread freezes the WHOLE server for U[100, 500] ms about every --gc-interval-ms.
//        This is the classic case Gil Tene uses to show coordinated omission.
//
// Capacity note (request mode): the mean service time is
//   E[S] = 0.99 * 0.1 ms + 0.01 * 300 ms = 3.1 ms, so about 320 requests/s per connection.
// An open-loop client above that rate makes the queue grow without bound (which is also a
// truth that a closed loop never shows).
//
// Usage: dummy_server --port 8080 --stall-mode request|global|none

#include <atomic>
#include <cstdio>
#include <random>
#include <string>
#include <thread>

#include "../common/args.hpp"
#include "../common/net.hpp"
#include "../common/timer.hpp"

using namespace tl;

struct Config {
    int port;
    bool global_mode;
    double stall_prob;
    int stall_min_ms, stall_max_ms;
    int service_us;
    int gc_interval_ms;
};

static Config g_cfg;
static TscClock g_clk;
static std::atomic<uint64_t> g_stall_until_ns{0};  // global mode only
static std::atomic<uint64_t> g_requests{0}, g_stalls{0};

static const char kResponse[] =
    "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: 4\r\n\r\npong";

static void sleep_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

// Handle one request: apply the injected delay, then let the caller answer.
static void handle_one(std::mt19937_64& rng) {
    g_requests.fetch_add(1, std::memory_order_relaxed);

    if (g_cfg.global_mode) {
        // Stop-the-world: while a pause is in progress, wait until it ends.
        uint64_t until = g_stall_until_ns.load(std::memory_order_acquire);
        while (g_clk.now_ns() < until) {
            sleep_ms(1);
            until = g_stall_until_ns.load(std::memory_order_acquire);
        }
    } else {
        std::uniform_real_distribution<double> u01(0.0, 1.0);
        if (u01(rng) < g_cfg.stall_prob) {
            std::uniform_int_distribution<int> d(g_cfg.stall_min_ms, g_cfg.stall_max_ms);
            g_stalls.fetch_add(1, std::memory_order_relaxed);
            sleep_ms(d(rng));
            return;
        }
    }
    // Fast path: busy-spin for the service time (sleeping is too coarse below 1 ms).
    spin_until(g_clk, g_clk.now_ns() + (uint64_t)g_cfg.service_us * 1000);
}

static void serve_connection(socket_t c, uint64_t seed) {
    set_nodelay(c);
    std::mt19937_64 rng(seed);
    char buf[16 * 1024];
    int have = 0;
    for (;;) {
        int n = recv(c, buf + have, (int)sizeof(buf) - have, 0);
        if (n <= 0) break;
        have += n;
        // Split pipelined requests: each one ends with "\r\n\r\n".
        int start = 0;
        for (int i = 3; i < have; ++i) {
            if (buf[i - 3] == '\r' && buf[i - 2] == '\n' && buf[i - 1] == '\r' && buf[i] == '\n') {
                // Every request is treated as /ping (no routing).
                handle_one(rng);
                if (!send_all(c, kResponse, (int)sizeof(kResponse) - 1)) { tl_close(c); return; }
                start = i + 1;
            }
        }
        // Move the incomplete request to the front of the buffer.
        if (start > 0) {
            std::memmove(buf, buf + start, (size_t)(have - start));
            have -= start;
        }
        if (have == (int)sizeof(buf)) break;  // request too large: close the connection
    }
    tl_close(c);
}

// Background thread for global mode: sleep about one interval, then open a stall window
// for the whole server.
static void gc_thread() {
    std::mt19937_64 rng(42);
    std::uniform_int_distribution<int> pause(g_cfg.stall_min_ms, g_cfg.stall_max_ms);
    std::uniform_int_distribution<int> jitter(-g_cfg.gc_interval_ms / 4, g_cfg.gc_interval_ms / 4);
    for (;;) {
        sleep_ms(g_cfg.gc_interval_ms + jitter(rng));
        int p = pause(rng);
        g_stall_until_ns.store(g_clk.now_ns() + (uint64_t)p * 1000000ULL, std::memory_order_release);
        g_stalls.fetch_add(1, std::memory_order_relaxed);
        sleep_ms(p);
    }
}

int main(int argc, char** argv) {
    g_cfg.port = (int)arg_int(argc, argv, "--port", 8080);
    const std::string mode = arg_str(argc, argv, "--stall-mode", "request");
    g_cfg.global_mode = mode == "global";
    g_cfg.stall_prob = mode == "none" ? 0.0 : arg_dbl(argc, argv, "--stall-prob", 0.01);
    g_cfg.stall_min_ms = (int)arg_int(argc, argv, "--stall-min-ms", 100);
    g_cfg.stall_max_ms = (int)arg_int(argc, argv, "--stall-max-ms", 500);
    g_cfg.service_us = (int)arg_int(argc, argv, "--service-us", 100);
    g_cfg.gc_interval_ms = (int)arg_int(argc, argv, "--gc-interval-ms", 2000);

    NetInit net;
    g_clk.calibrate();

    const char* bind_host = arg_str(argc, argv, "--bind", "127.0.0.1");
    socket_t ls = tcp_listen(bind_host, (uint16_t)g_cfg.port);
    if (ls == TL_INVALID_SOCKET) { std::fprintf(stderr, "listen failed on port %d\n", g_cfg.port); return 1; }

    std::printf("[dummy_server] port=%d mode=%s stall_prob=%.4f stall=[%d,%d]ms service=%dus tsc=%.3fGHz\n",
                g_cfg.port, mode.c_str(), g_cfg.stall_prob,
                g_cfg.stall_min_ms, g_cfg.stall_max_ms, g_cfg.service_us, g_clk.ghz());
    std::fflush(stdout);

    if (g_cfg.global_mode) std::thread(gc_thread).detach();

    uint64_t seed = 1;
    for (;;) {
        socket_t c = accept(ls, nullptr, nullptr);
        if (c == TL_INVALID_SOCKET) continue;
        std::thread(serve_connection, c, seed++).detach();  // one thread per connection
    }
}
