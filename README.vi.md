[English](README.md) | **Tiếng Việt**

# NineSight: đo tail latency mà không giấu các lần server đứng

[![ci](https://github.com/HThiuhiu/NineSight-/actions/workflows/ci.yml/badge.svg)](https://github.com/HThiuhiu/NineSight-/actions/workflows/ci.yml)

Hai phần trong một repo nhỏ:

- **Bộ tạo tải C++17 tính latency từ lúc request *đáng lẽ* được gửi** (open loop). Khi server đứng, thời gian
  request phải chờ được tính đủ. Benchmark closed-loop thông thường làm mất phần này (coordinated omission).
- **Phần phân tích Python ước lượng percentile hiếm (p99.99) từ 10.000 mẫu** bằng lý thuyết giá trị cực trị
  (peaks over threshold + phân phối Pareto tổng quát), kiểm lại bằng một lần chạy 600.000 mẫu.

![Coordinated omission](results/fig1_coordinated_omission.png)

## Kết quả

Cấu hình: một laptop (Intel Core i7-13700H, Windows 11, MinGW-w64 g++ 12.1), client và server chạy qua loopback,
một kết nối. Server thử chạy chế độ `global`: cả server đứng 100 đến 500 ms (phân phối đều) khoảng mỗi 2 s, giống
một lần dừng toàn bộ của bộ gom rác. Tải: 2.000 request mỗi giây.

Mọi con số trong mục này lấy từ một lần chạy `scripts/run_demo` ngày 2026-11-28 với code trong repo này. File nằm
trong [`results/`](results): [`summary.json`](results/summary.json) và log console
[`run_log.txt`](results/run_log.txt).

**1. Coordinated omission.** Cùng một server, đo hai cách:

| Cách đo | p50 | p99 | p99.9 |
|---|---:|---:|---:|
| Closed loop (benchmark thông thường) | 0.27 ms | **0.68 ms** | 0.86 ms |
| Open loop (NineSight) | 0.31 ms | **399 ms** | 476 ms |

Closed loop báo p99 **thấp hơn thật 584 lần**. Lúc server đứng thì client cũng chờ theo, nên mỗi lần đứng chỉ
thêm một mẫu chậm, thay cho hàng trăm request đã tới hạn gửi.

**2. Harness tự kiểm tra.** Trong lần chạy 300 s, scheduler trễ 0.3 µs ở trung vị và 60 µs ở p99.9, bằng 0.013%
của p99.9 mà nó đo được. Không bỏ lượt gửi nào trong 602.000 lượt theo lịch, không request nào hết giờ. Lần trễ
lớn nhất là 64 ms, khi Windows tạm dừng thread đang spin. Phần trễ đó đã nằm trong latency báo ra, vì latency
tính từ lúc định gửi. Histogram bộ nhớ cố định khớp percentile chính xác trong 0.1% (unit test, 1 triệu mẫu
log-normal).

**3. EVT từ 10.000 mẫu so với lần chạy 600.000 mẫu** (hình 2). Sai số của ước lượng:

| 10.000 mẫu lấy thế nào | Số lần đứng độc lập | p99 | p99.9 | p99.99 |
|---|---:|---:|---:|---:|
| Dày: 5 s, giữ mọi request | 2 | −17.8% | −25.7% | −29.2% |
| Thưa: 100 s cùng tải, giữ 1 trong 20 request | 31 | −5.8% | −3.6% | **−3.3%** |

Cùng cỡ mẫu, độ chính xác khác hẳn: điều quyết định là mẫu phủ bao nhiêu lần đứng độc lập. Công cụ đếm số này và
cảnh báo khi dưới 30. Trên mẫu thưa, phép fit cho ξ = −0.44 (lý thuyết cho server này: −0.5) và cận trên 506 ms
(latency lớn nhất trong lần chạy dài: 516 ms). Khoảng tin cậy 95% ở p99.99 là 431 đến 505 ms; giá trị đo được,
505.3 ms, nằm ngay trên khoảng đó.

**4. EVT so với percentile thường** (hình 4, 40 lần lấy mẫu ngẫu nhiên mỗi cỡ mẫu). Trong lần chạy này EVT
**không** tiết kiệm mẫu hơn: để đạt cùng sai số, percentile thường chỉ cần khoảng 0.5 lần (p99.9) và 0.7 lần
(p99.99) số mẫu của EVT. Từ 5.000 đến 10.000 mẫu, cả hai chạm sàn nhiễu của ground truth (khoảng 1%). Lần chạy
trước cho dấu ngược lại (xem bên dưới), nên với đuôi bị chặn này không có lợi thế đáng tin.

| | |
|---|---|
| ![EVT vs truth](results/fig2_evt_vs_truth.png) | ![Threshold diagnostics](results/fig3_threshold_diagnostics.png) |
| ![Sample efficiency](results/fig4_sample_efficiency.png) | |

### Hai lần chạy, cách nhau khoảng bảy tuần

Lần 1 là dữ liệu của commit đầu tiên (`361f622`, tháng 10/2026); số của nó nằm ở
[`results/earlier_runs/2026-10_summary.json`](results/earlier_runs/2026-10_summary.json). Lần 2 là lần ở trên.
Cùng laptop, cùng tham số.

| | Lần 1 (2026-10) | Lần 2 (2026-11-28) |
|---|---:|---:|
| Open loop: p99 / p99.9 / p99.99 | 397.5 / 474.6 / 501.6 ms | 398.6 / 475.4 / 505.3 ms |
| Closed loop: p99 | 0.38 ms | 0.68 ms |
| Closed loop báo p99 thấp hơn | 1.052 lần | 584 lần |
| EVT, mẫu thưa: sai số ở p99.99 | −3.1% | −3.3% |
| EVT, mẫu dày: sai số ở p99.99 | −37.7% (3 lần đứng) | −29.2% (2 lần đứng) |
| ξ fit được (lý thuyết: −0.5) | −0.41 | −0.44 |
| Số mẫu để cùng sai số, percentile thường / EVT (p99.9, p99.99) | 1.3, 2.1 | 0.5, 0.7 |

Cái lặp lại: đuôi open-loop (lệch dưới 1%), sai số EVT trên mẫu thưa, và việc EVT hỏng trên mẫu dày. Cái không
lặp lại: mức sàn của closed loop, thứ thay đổi theo việc laptop đang làm gì khác, nên "thấp hơn bao nhiêu lần" ở
đây là 600 đến 1.000; và tỉ lệ tiết kiệm mẫu, đổi dấu giữa hai lần chạy.

## Cách hoạt động

```
                         ┌─ringA─> [Sender] ─ringB─> [Receiver] ─> HdrHistogram ─┐
[Scheduler: TSC spin] ───┤          (per connection, lock-free SPSC rings)        ├─> .hgrm / CSV ─> Python EVT
  intended_i = t0 + i/λ  └─ringA─> [Sender] ─ringB─> [Receiver] ─> HdrHistogram ─┘
```

- **Scheduler không bao giờ chạm socket**, nên server hay mạng không thể chặn nó. Ring đầy thì đếm `dropped`;
  lịch không dừng.
- **Latency = lúc nhận − lúc định gửi**, nên thời gian request chờ khi server đứng được tính đủ.
- **Không cấp phát, không khóa trong lúc đo**: ring, histogram và bộ đệm mẫu thô được cấp phát trước. Các thread
  nối nhau bằng ring một-producer / một-consumer; mỗi thread giữ histogram riêng.
- **Tự kiểm tra**: harness ghi độ trễ của chính scheduler và cảnh báo khi độ trễ đó lớn hơn 5% của p99.9 đo được.
- **Timeout trung thực**: request chưa có response khi kết thúc vẫn được ghi, với latency cận dưới.

```
common/      timer.hpp (đồng hồ rdtsc) · hdr_histogram.hpp · spsc_ring.hpp · net.hpp · args.hpp
target/      dummy_server.cpp      HTTP /ping; chế độ stall: request (1% request) | global (cả server) | none
harness/     closed_loop.cpp       closed loop ngây thơ (sai có chủ đích) + phép bù CO của HdrHistogram
             open_loop.cpp         harness open-loop (N kết nối, warm-up, giữ 1 trong K mẫu thô)
analysis/    evt_gpd.py            fit POT/GPD, declustering, CI bằng block bootstrap, chẩn đoán ngưỡng
             plot_validation.py    fig1 đến fig4 + summary.json + kiểm tính dừng
tests/       test_core.cpp         histogram so với percentile chính xác, ring (một và hai thread), đồng hồ
             test_evt.py           quantile GPD so với SciPy, tìm lại tham số, declustering, cảnh báo
scripts/     run_demo.sh, run_demo.ps1     build → test → đo → EVT → hình
results/     dữ liệu, hình, summary.json và run_log.txt của lần chạy báo cáo ở trên
```

## Phương pháp EVT

1. **Ngưỡng** u = quantile 95% của mẫu, kiểm bằng đồ thị mean residual life (phải tuyến tính) và độ ổn định của
   ξ theo ngưỡng (hình 3).
2. **Fit** GPD lên phần vượt ngưỡng `y = x − u` bằng maximum likelihood (`scipy.stats.genpareto.fit(floc=0)`).
3. **Quantile**: `x_p = u + (σ/ξ)·[((1−p)/ζ_u)^(−ξ) − 1]`, với `ζ_u = n_u/n`.
4. **Phụ thuộc thời gian**: một lần đứng sinh ra cả nghìn mẫu chậm liên tiếp, nên các điểm vượt ngưỡng tụ thành
   cụm. Runs declustering đếm số **sự kiện cực trị độc lập** (in cảnh báo khi dưới 30), và **moving-block
   bootstrap** cho khoảng tin cậy giữ nguyên cấu trúc cụm.
5. **Kiểm với lý thuyết**: với pause D ~ U[a, b], `P(L > x) ∝ (b − x)²` gần cận trên, chính xác là GPD với
   **ξ = −½**.

Phần toán viết đầy đủ trong docstring của [analysis/evt_gpd.py](analysis/evt_gpd.py).

## Build và chạy

Cần g++ hỗ trợ C++17 và Python 3.10 trở lên với các gói trong `requirements.txt`.

Linux:

```bash
python3 -m pip install -r requirements.txt
make all test                                         # build + unit test C++ và Python
bash scripts/run_demo.sh 2>&1 | tee results/run_log.txt   # chạy đầy đủ, khoảng 8 phút
LONG_SECONDS=60 bash scripts/run_demo.sh              # bản nhanh
```

Windows (MinGW-w64, PowerShell):

```powershell
python -m pip install -r requirements.txt
mingw32-make all test
powershell -ExecutionPolicy Bypass -File scripts\run_demo.ps1 > results\run_log.txt 2>&1   # khoảng 8 phút
powershell -ExecutionPolicy Bypass -File scripts\run_demo.ps1 -LongSeconds 60              # bản nhanh
```

Lần chạy đầy đủ ghi lại mọi thứ trong `results/`. Muốn thử từng công cụ:

```bash
./build/dummy_server --port 8080 --stall-mode global &
./build/closed_loop --requests 30000 --out results/closed
./build/open_loop --rate 2000 --duration-s 10 --warmup-s 1 --out results/open --raw-out results/open_raw.csv
python3 analysis/evt_gpd.py results/open_raw.csv
```

Đã thử với g++ 12.1 (MinGW-w64, Windows 11, Python 3.13) và g++ 13.3 (Ubuntu 24.04 trong WSL2, Python 3.12):
không cảnh báo với `-Wall -Wextra`, mọi test qua, cả chuỗi chạy được trên cả hai. Workflow CI lặp lại phần build,
test và một lượt chạy ngắn cả chuỗi trên Ubuntu.

## Bài học rút ra

- **Đếm sự kiện, không đếm request.** 10.000 mẫu liên tiếp trong 5 s chỉ chứa 2 hoặc 3 lần đứng, và ước lượng EVT
  thấp hơn thật 30 đến 40%. Cùng 10.000 mẫu nhưng rải trên 100 s (khoảng 30 lần đứng) thì chỉ lệch vài phần trăm.
- **Lấy mẫu ở cùng tải.** Lấy mẫu ở rate thấp hơn làm đổi phân phối (backlog sau mỗi pause tăng theo λ·D). Cách
  đúng là giữ nguyên tải và chỉ *ghi* 1 trong K request (`--raw-every K`), như sampled tracing trong production.
- **Ground truth phải dừng (stationary).** Một lần chạy trước bị một sự kiện của hệ điều hành khoảng 660 ms, thứ
  không có trong mô hình server: p99.99 nhảy từ khoảng 500 ms lên 640 ms. Trong cùng phiên đó chính scheduler bị
  đóng băng 220 ms, và phần tự kiểm tra đã gắn cờ (độ trễ ở p99.9 = 25% của p99.9 đo được). Log console đó được
  giữ ở [`results/earlier_runs/flagged_run_log.txt`](results/earlier_runs/flagged_run_log.txt).
  `plot_validation.py` nay kiểm p99.9 theo từng cửa sổ 30 s và gắn cờ lần chạy không dừng.
- **EVT không tạo ra thông tin chưa quan sát.** Với đuôi bị chặn (ξ < 0) như ở đây, percentile thường đã tốt và
  EVT không cho lợi thế đáng tin về độ chính xác. Thứ nó thêm là một ước lượng vượt ra ngoài mẫu (p99.99 từ
  10.000 mẫu) kèm khoảng tin cậy, và số sự kiện độc lập để biết khi nào không nên tin.

## Hạn chế và việc tiếp theo

- **Số liệu đo trên Windows**, qua loopback, một kết nối ở 2.000 request/s. Trên Linux code build được, qua test
  và chạy được cả chuỗi, nhưng chỉ có WSL2 để thử: đó là máy ảo nên không báo số thời gian của nó. Việc tiếp
  theo: một máy Linux thật, với `SCHED_FIFO` và một core cô lập cho scheduler.
- **Chưa ghim thread vào core.** Trên Windows scheduler chạy ở mức ưu tiên time-critical mà vẫn bị tạm dừng tới
  64 ms trong lần chạy dài.
- **Server thử** dùng một thread mỗi kết nối và I/O chặn. Cần server epoll/IOCP để đo tải cao hơn.
- **Mới thử đuôi bị chặn.** Workload đuôi nặng (pause ~ Pareto, ξ > 0) là nơi EVT được kỳ vọng hơn hẳn percentile
  thường; điều đó chưa được chứng minh ở đây.
