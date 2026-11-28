**English** | [Tiếng Việt](README.vi.md)

# NineSight: tail-latency measurement that does not hide the stalls

[![ci](https://github.com/HThiuhiu/NineSight-/actions/workflows/ci.yml/badge.svg)](https://github.com/HThiuhiu/NineSight-/actions/workflows/ci.yml)

Two things in one small repository:

- **A C++17 load tester that measures latency from the time a request was *meant* to be sent** (open loop).
  When the server stalls, the time requests spend waiting is counted in full. A normal closed-loop benchmark
  loses it (coordinated omission).
- **A Python analysis that estimates rare percentiles (p99.99) from 10,000 samples** with extreme value theory
  (peaks over threshold + generalized Pareto distribution), checked against a run of 600,000 samples.

![Coordinated omission](results/fig1_coordinated_omission.png)

## Results

Setup: one laptop (Intel Core i7-13700H, Windows 11, MinGW-w64 g++ 12.1), client and server on loopback, one
connection. The test server runs in `global` mode: the whole server freezes for 100 to 500 ms (uniform) about every
2 s, like a stop-the-world garbage collector. Load: 2,000 requests per second.

Every number in this section comes from one run of `scripts/run_demo` on 2026-11-28 with the code in this
repository. The files are in [`results/`](results): [`summary.json`](results/summary.json) and the console output
[`run_log.txt`](results/run_log.txt).

**1. Coordinated omission.** The same server, measured two ways:

| Method | p50 | p99 | p99.9 |
|---|---:|---:|---:|
| Closed loop (the usual benchmark) | 0.27 ms | **0.68 ms** | 0.86 ms |
| Open loop (NineSight) | 0.31 ms | **399 ms** | 476 ms |

The closed loop reports a p99 that is **584× too low**. While the server is frozen the client waits too, so each
freeze adds one slow sample instead of the hundreds of requests that were due.

**2. The harness checks itself.** In the 300 s run the scheduler was late by 0.3 µs at the median and 60 µs at
p99.9, which is 0.013% of the p99.9 it measured. It dropped 0 of 602,000 scheduled sends and no request timed out.
Its worst delay was 64 ms, when Windows descheduled the spinning thread. That delay is inside the reported
latency, because latency counts from the intended send time. The fixed-memory histogram agrees with exact
percentiles within 0.1% (unit test, 1M log-normal samples).

**3. EVT from 10,000 samples against the 600,000-sample run** (fig. 2). Error of the estimate:

| The 10,000 samples | Independent stalls | p99 | p99.9 | p99.99 |
|---|---:|---:|---:|---:|
| Dense: 5 s, every request | 2 | −17.8% | −25.7% | −29.2% |
| Sparse: 100 s at the same load, 1 request in 20 kept | 31 | −5.8% | −3.6% | **−3.3%** |

Same sample size, very different accuracy: what matters is how many independent stalls the sample covers. The
tool counts them and warns below 30. On the sparse sample the fit gives ξ = −0.44 (theory for this server: −0.5)
and an upper end of 506 ms (largest latency in the long run: 516 ms). Its 95% interval at p99.99 is 431 to 505 ms;
the measured value, 505.3 ms, sits just above it.

**4. EVT against the plain percentile** (fig. 4, 40 random draws per sample size). In this run EVT was **not**
more sample-efficient: for the same error, the plain percentile needed about 0.5× (p99.9) and 0.7× (p99.99) as
many samples as EVT. From 5,000 to 10,000 samples both methods reach the noise floor of the ground truth (about
1%). An earlier run gave the opposite sign (see below), so on this bounded tail there is no reliable gain.

| | |
|---|---|
| ![EVT vs truth](results/fig2_evt_vs_truth.png) | ![Threshold diagnostics](results/fig3_threshold_diagnostics.png) |
| ![Sample efficiency](results/fig4_sample_efficiency.png) | |

### Two runs, about seven weeks apart

Run 1 is the data of the first commit (`361f622`, October 2026); its numbers are in
[`results/earlier_runs/2026-10_summary.json`](results/earlier_runs/2026-10_summary.json). Run 2 is the one above.
Same laptop, same parameters.

| | Run 1 (2026-10) | Run 2 (2026-11-28) |
|---|---:|---:|
| Open loop: p99 / p99.9 / p99.99 | 397.5 / 474.6 / 501.6 ms | 398.6 / 475.4 / 505.3 ms |
| Closed loop: p99 | 0.38 ms | 0.68 ms |
| Closed-loop p99 too low by | 1,052× | 584× |
| EVT, sparse sample: error at p99.99 | −3.1% | −3.3% |
| EVT, dense sample: error at p99.99 | −37.7% (3 stalls) | −29.2% (2 stalls) |
| Fitted ξ (theory: −0.5) | −0.41 | −0.44 |
| Samples for equal error, plain percentile / EVT (p99.9, p99.99) | 1.3, 2.1 | 0.5, 0.7 |

What repeats: the open-loop tail (within 1%), the EVT error on the sparse sample, the failure on the dense one.
What does not: the closed-loop floor, which moves with what else the laptop is doing, so "how many times too low"
is 600 to 1,000 here; and the sample-efficiency ratio, which changes sign between runs.

## How it works

```
                         ┌─ringA─> [Sender] ─ringB─> [Receiver] ─> HdrHistogram ─┐
[Scheduler: TSC spin] ───┤          (per connection, lock-free SPSC rings)        ├─> .hgrm / CSV ─> Python EVT
  intended_i = t0 + i/λ  └─ringA─> [Sender] ─ringB─> [Receiver] ─> HdrHistogram ─┘
```

- **The scheduler never touches a socket**, so neither the server nor the network can block it. A full ring is
  counted as `dropped`; the schedule does not stop.
- **Latency = receive time − intended send time**, so the time a request waits while the server is stalled is
  counted in full.
- **No allocation and no lock while measuring**: rings, histograms and the raw-sample buffer are allocated up
  front. Threads talk through single-producer/single-consumer rings; each thread owns its histogram.
- **Self-check**: the harness records the lag of its own scheduler and warns when that lag is more than 5% of the
  p99.9 it measured.
- **Honest timeouts**: a request without a response at the end is still recorded, with a lower-bound latency.

```
common/      timer.hpp (rdtsc clock) · hdr_histogram.hpp · spsc_ring.hpp · net.hpp · args.hpp
target/      dummy_server.cpp      HTTP /ping; stall modes: request (1% of requests) | global (whole server) | none
harness/     closed_loop.cpp       the naive closed loop (wrong on purpose) + HdrHistogram's CO correction
             open_loop.cpp         the open-loop harness (N connections, warm-up, raw sampling of 1 in K)
analysis/    evt_gpd.py            POT/GPD fit, declustering, block-bootstrap CI, threshold diagnostics
             plot_validation.py    fig1 to fig4 + summary.json + the stationarity check
tests/       test_core.cpp         histogram vs exact percentiles, ring (one and two threads), clock
             test_evt.py           GPD quantile vs SciPy, parameter recovery, declustering, the warning
scripts/     run_demo.sh, run_demo.ps1     build → tests → benchmark → EVT → figures
results/     data, figures, summary.json and run_log.txt of the run reported above
```

## The EVT method

1. **Threshold** u = the 95% quantile of the sample, checked with the mean-residual-life plot (should be linear)
   and the stability of ξ across thresholds (fig. 3).
2. **Fit** a GPD to the excesses `y = x − u` by maximum likelihood (`scipy.stats.genpareto.fit(floc=0)`).
3. **Quantile**: `x_p = u + (σ/ξ)·[((1−p)/ζ_u)^(−ξ) − 1]`, with `ζ_u = n_u/n`.
4. **Time dependence**: one stall produces a thousand slow samples in a row, so exceedances come in clusters.
   Runs declustering counts the **independent extreme events** (a warning is printed below 30), and a
   **moving-block bootstrap** gives confidence intervals that keep the cluster structure.
5. **Check against theory**: with pauses D ~ U[a, b], `P(L > x) ∝ (b − x)²` near the upper end, which is exactly
   a GPD with **ξ = −½**.

The maths is written out in the docstring of [analysis/evt_gpd.py](analysis/evt_gpd.py).

## Build and run

Needs a C++17 g++ and Python 3.10 or newer with the packages in `requirements.txt`.

Linux:

```bash
python3 -m pip install -r requirements.txt
make all test                                         # build + C++ and Python unit tests
bash scripts/run_demo.sh 2>&1 | tee results/run_log.txt   # the full run, about 8 minutes
LONG_SECONDS=60 bash scripts/run_demo.sh              # quick version
```

Windows (MinGW-w64, PowerShell):

```powershell
python -m pip install -r requirements.txt
mingw32-make all test
powershell -ExecutionPolicy Bypass -File scripts\run_demo.ps1 > results\run_log.txt 2>&1   # about 8 minutes
powershell -ExecutionPolicy Bypass -File scripts\run_demo.ps1 -LongSeconds 60              # quick version
```

The full run rewrites everything in `results/`. To try the tools one at a time:

```bash
./build/dummy_server --port 8080 --stall-mode global &
./build/closed_loop --requests 30000 --out results/closed
./build/open_loop --rate 2000 --duration-s 10 --warmup-s 1 --out results/open --raw-out results/open_raw.csv
python3 analysis/evt_gpd.py results/open_raw.csv
```

Tested with g++ 12.1 (MinGW-w64, Windows 11, Python 3.13) and g++ 13.3 (Ubuntu 24.04 under WSL2, Python 3.12):
no warnings under `-Wall -Wextra`, all tests pass, and the whole pipeline runs on both. The CI workflow repeats
the build, the tests and a short end-to-end run on Ubuntu.

## What I learned

- **Count events, not requests.** 10,000 consecutive samples over 5 s hold 2 or 3 stalls, and the EVT estimate
  is 30 to 40% too low. The same 10,000 samples spread over 100 s (about 30 stalls) are a few percent off.
- **Sample at the same load.** Sampling at a lower rate changes the distribution (the backlog after each pause
  grows with λ·D). The right way is to keep the load and *record* 1 request in K (`--raw-every K`), like sampled
  tracing in production.
- **A ground truth must be stationary.** An earlier run was hit by an OS event of about 660 ms that the server
  model does not contain: p99.99 jumped from about 500 ms to 640 ms. In the same session the scheduler itself was
  frozen for 220 ms, and the self-check flagged it (lag at p99.9 = 25% of the measured p99.9). That console
  output is kept in [`results/earlier_runs/flagged_run_log.txt`](results/earlier_runs/flagged_run_log.txt).
  `plot_validation.py` now checks p99.9 per 30 s window and flags a run that is not stationary.
- **EVT does not create information that was not observed.** On a bounded tail (ξ < 0) like this one, the plain
  percentile is already good and EVT showed no reliable gain in accuracy. What it adds is an estimate beyond the
  sample (p99.99 from 10,000 samples) with a confidence interval, and a count of independent events that says
  when not to trust it.

## Limits and next steps

- **The numbers were measured on Windows**, on loopback, with one connection at 2,000 requests/s. On Linux the
  code builds, passes its tests and runs end to end, but only WSL2 was available: it is a virtual machine, so its
  timings are not reported. Next: a real Linux machine, with `SCHED_FIFO` and an isolated core for the scheduler.
- **No thread pinning yet.** On Windows the scheduler runs at time-critical priority and was still descheduled
  for up to 64 ms in the long run.
- **The test server** uses one thread per connection and blocking I/O. An epoll/IOCP server is needed to measure
  higher loads.
- **Only a bounded tail was tested.** A heavy-tailed workload (pauses ~ Pareto, ξ > 0) is where EVT should beat
  the plain percentile clearly; that is not shown here.
