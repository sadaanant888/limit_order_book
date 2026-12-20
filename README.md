# Low-Latency Limit Order Book & Matching Engine (C++20)

A price-time priority matching engine built in modern C++20, engineered from an STL baseline (`std::map` + `std::list` + `std::unordered_map`) up to a zero-allocation hot path and a cache-aligned lock-free multi-threaded pipeline.

## Architecture

```mermaid
flowchart LR
    P["Producer Thread (Feed)"] -->|"try_push (acquire/release)"| Q["SPSCRingBuffer<OrderCommand, N> (Cache-Line Isolated)"]
    Q -->|"try_pop (acquire/release)"| C["Consumer / Matcher Thread"]
    C -->|"Add / Cancel / Modify"| F["FastOrderBook"]
    F --> L["Sorted Price Ladders (Bids/Asks, best at .back())"]
    F --> M["FlatHashMap<Order_id, uint32_t> (Open Addressing)"]
    F --> O["ObjectPool<OrderNode> (Pre-allocated, 32-bit indices)"]
```

## Key Low-Latency Optimizations

1. **Compact Cache-Friendly Data Modeling (`include/types.hpp`)**
   - Fixed-point `int64_t` tick prices (avoids floating-point rounding error and overhead).
   - `Order` and `Trade` structs ordered largest-to-smallest with 1-byte `enum class : std::uint8_t` fields, locked at `32` bytes via `static_assert`.
2. **Pre-Allocated Slab Pool + Intrusive Lists (`include/object_pool.hpp`, `include/fast_order_book.hpp`)**
   - Eliminates hot-path `new`/`delete` calls via a contiguous `ObjectPool<OrderNode>` addressed by 32-bit slot indices (`uint32_t`).
   - Intrusive doubly-linked FIFO queues per price level enable `O(1)` fill pops and `O(1)` mid-queue cancels without `std::list` node allocations.
3. **Cache-Local Open-Addressing Index & Contiguous Price Ladders (`include/flat_hash_map.hpp`)**
   - Replaces `std::unordered_map` (per-node heap allocations) with a contiguous open-addressing hash map using SplitMix64 mixing and in-place tombstone rehashing.
   - Keeps best bid/ask at `.back()` of contiguous `std::vector<PriceLevel>` ladders so sweeping the top of the book is an `O(1)` `pop_back()`.
4. **Lock-Free SPSC Ring Buffer (`include/spsc_queue.hpp`, `include/matching_pipeline.hpp`)**
   - Power-of-2 capacity with bitwise index masking (`& (Capacity - 1)`), `std::memory_order_acquire`/`release` synchronization, local index caching (`cached_head_`, `cached_tail_`), and `alignas(kCacheLineSize)` isolation (`128` bytes on Apple Silicon `arm64`, `64` bytes on x86-64) to prevent false sharing.

## Benchmarks (Apple Silicon `arm64`, Apple Clang 17.0.0 `-O3`)

Workload: **250,000** mixed order-flow operations (25,000 warmup; 60% Limit/IOC Add, 25% Cancel, 15% Modify) + **2,000,000** inter-thread queue messages.

### Single-Engine Comparison

| Engine | Throughput | Mean | p50 | p95 | p99 | p99.9 |
|---|---:|---:|---:|---:|---:|---:|
| Baseline STL (`OrderBook`) | 6.08M ops/s | 134 ns | 84 ns | 375 ns | 584 ns | 1,459 ns |
| Optimized (`FastOrderBook`) | **11.44M ops/s** | **59 ns** | **42 ns** | **125 ns** | **208 ns** | **1,084 ns** |

- **1.88x** throughput improvement
- **55.85%** reduction in mean latency
- **64.38%** reduction in p99 tail latency

### Inter-Thread Queue & Pipeline

| Component | Throughput | Speedup |
|---|---:|---:|
| `std::mutex` + `std::queue` (2M msgs) | 23.66M msgs/s | 1.00x |
| Lock-Free `SPSCRingBuffer` (2M msgs) | **127.27M msgs/s** | **5.38x** |
| End-to-End 2-Thread `MatchingPipeline` | **14.80M orders/s** | — |

## Correctness & Verification

The test suite (`tests/test_main.cpp`) verifies:
- Core matching semantics (`Limit`, `Market`, `IOC`, partial fills, multi-level sweeps, Price-Time FIFO, `modify_order` priority preservation/loss, `cancel_order`, invalid/duplicate guards) on both `OrderBook` and `FastOrderBook`.
- `ObjectPool` lifecycle and `FlatHashMap` tombstone churn under heavy delete/re-insert load.
- **Differential Fuzzing:** 50,000 randomized Add/Cancel/Modify/Market/IOC operations checked step-by-step against the STL `OrderBook` oracle (`trades`, `best_bid`, `best_ask`, `spread`, `order_count`).
- **Concurrency Stress:** 500,000 sequential items across threads in `SPSCRingBuffer` + 30,000-command end-to-end parity in `MatchingPipeline`.

## Build & Run

Using `make` (zero external dependencies):
```bash
make all        # Build app, tests, and benchmarks
make test       # Run all unit, differential fuzz, and concurrency tests
make ubsan      # Run tests with UndefinedBehaviorSanitizer
make sanitize   # Run tests with AddressSanitizer + UndefinedBehaviorSanitizer
make bench      # Run latency & throughput benchmarks
./build/lob_app # Run sample demo
```

Using `CMake`:
```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
```
