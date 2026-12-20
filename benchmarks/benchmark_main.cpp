#include <algorithm>
#include <chrono>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <queue>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "fast_order_book.hpp"
#include "matching_pipeline.hpp"
#include "order_book.hpp"
#include "spsc_queue.hpp"

namespace {

using Clock = std::chrono::steady_clock;

template <typename T>
inline void do_not_optimize(const T& val) {
    asm volatile("" : : "r,m"(val) : "memory");
}

struct LatencyStats {
    double ops_per_sec = 0.0;
    double mean_ns = 0.0;
    double p50_ns = 0.0;
    double p95_ns = 0.0;
    double p99_ns = 0.0;
    double p999_ns = 0.0;
};

struct WorkloadOp {
    enum class Kind : std::uint8_t { Add, Cancel, Modify };
    Kind kind;
    Order order;
};

std::vector<WorkloadOp> generate_mixed_workload(std::size_t num_ops, std::uint64_t seed) {
    std::mt19937_64 rng(seed);
    std::uniform_int_distribution<int> op_dist(0, 99);
    std::uniform_int_distribution<Price> price_dist(9900, 10100);
    std::uniform_int_distribution<Quantity> qty_dist(1, 50);
    std::uniform_int_distribution<int> side_dist(0, 1);

    std::vector<WorkloadOp> ops;
    ops.reserve(num_ops);
    std::vector<Order_id> live_ids;
    live_ids.reserve(num_ops);
    Order_id next_id = 1;

    for (std::size_t i = 0; i < num_ops; ++i) {
        const int r = op_dist(rng);
        if (r < 60 || live_ids.empty()) {
            const Side side = (side_dist(rng) == 0) ? Side::Buy : Side::Sell;
            const OrderType type = (r >= 52) ? OrderType::IOC : OrderType::Limit;
            const Order order{next_id++, price_dist(rng), qty_dist(rng), side, type};
            ops.push_back(WorkloadOp{WorkloadOp::Kind::Add, order});
            if (type == OrderType::Limit) {
                live_ids.push_back(order.id);
            }
        } else if (r < 85) {
            const std::size_t idx = rng() % live_ids.size();
            const Order_id id = live_ids[idx];
            live_ids[idx] = live_ids.back();
            live_ids.pop_back();
            ops.push_back(WorkloadOp{WorkloadOp::Kind::Cancel, Order{id, 0, 0, Side::Buy, OrderType::Limit}});
        } else {
            const std::size_t idx = rng() % live_ids.size();
            const Order_id id = live_ids[idx];
            ops.push_back(WorkloadOp{
                WorkloadOp::Kind::Modify,
                Order{id, price_dist(rng), qty_dist(rng), Side::Buy, OrderType::Limit}});
        }
    }
    return ops;
}

template <typename Book>
LatencyStats bench_book(const std::vector<WorkloadOp>& ops, std::size_t warmup_ops) {
    auto make_book = [&]() {
        if constexpr (std::is_same_v<Book, FastOrderBook>) {
            return Book(ops.size() + 1024);
        } else {
            return Book();
        }
    };
    Book book = make_book();
    std::vector<std::uint64_t> samples;
    samples.reserve(ops.size() - warmup_ops);

    std::size_t sink = 0;

    for (std::size_t i = 0; i < warmup_ops; ++i) {
        const auto& op = ops[i];
        if (op.kind == WorkloadOp::Kind::Add) {
            sink += book.add_order(op.order).size();
        } else if (op.kind == WorkloadOp::Kind::Cancel) {
            sink += book.cancel_order(op.order.id);
        } else {
            sink += book.modify_order(op.order.id, op.order.price, op.order.quantity).size();
        }
    }

    const auto total_start = Clock::now();
    for (std::size_t i = warmup_ops; i < ops.size(); ++i) {
        const auto& op = ops[i];
        const auto t0 = Clock::now();
        if (op.kind == WorkloadOp::Kind::Add) {
            if constexpr (std::is_same_v<Book, FastOrderBook>) {
                thread_local std::vector<Trade> scratch;
                book.add_order(op.order, scratch);
                sink += scratch.size();
            } else {
                sink += book.add_order(op.order).size();
            }
        } else if (op.kind == WorkloadOp::Kind::Cancel) {
            sink += book.cancel_order(op.order.id);
        } else {
            if constexpr (std::is_same_v<Book, FastOrderBook>) {
                thread_local std::vector<Trade> scratch;
                book.modify_order(op.order.id, op.order.price, op.order.quantity, scratch);
                sink += scratch.size();
            } else {
                sink += book.modify_order(op.order.id, op.order.price, op.order.quantity).size();
            }
        }
        const auto t1 = Clock::now();
        samples.push_back(static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count()));
    }
    const auto total_end = Clock::now();
    do_not_optimize(sink);

    const double total_sec = std::chrono::duration<double>(total_end - total_start).count();
    std::sort(samples.begin(), samples.end());

    double sum = 0.0;
    for (auto s : samples) {
        sum += static_cast<double>(s);
    }

    auto pct = [&](double p) -> double {
        const std::size_t idx = static_cast<std::size_t>(p * static_cast<double>(samples.size() - 1));
        return static_cast<double>(samples[idx]);
    };

    LatencyStats stats;
    stats.ops_per_sec = static_cast<double>(samples.size()) / total_sec;
    stats.mean_ns = sum / static_cast<double>(samples.size());
    stats.p50_ns = pct(0.50);
    stats.p95_ns = pct(0.95);
    stats.p99_ns = pct(0.99);
    stats.p999_ns = pct(0.999);
    return stats;
}

double bench_mutex_queue(std::size_t count) {
    std::mutex mtx;
    std::queue<Order> q;

    const auto t0 = Clock::now();
    std::thread producer([&]() {
        for (std::size_t i = 0; i < count; ++i) {
            std::lock_guard<std::mutex> lock(mtx);
            q.push(Order{i + 1, 10000, 10, Side::Buy, OrderType::Limit});
        }
    });

    std::size_t popped = 0;
    std::uint64_t sink = 0;
    std::thread consumer([&]() {
        while (popped < count) {
            std::lock_guard<std::mutex> lock(mtx);
            if (!q.empty()) {
                sink += q.front().id;
                q.pop();
                ++popped;
            }
        }
    });

    producer.join();
    consumer.join();
    const auto t1 = Clock::now();
    do_not_optimize(sink);

    return static_cast<double>(count) / std::chrono::duration<double>(t1 - t0).count();
}

double bench_spsc_queue(std::size_t count) {
    SPSCRingBuffer<Order, 65536> q;

    const auto t0 = Clock::now();
    std::thread producer([&]() {
        for (std::size_t i = 0; i < count; ++i) {
            const Order o{i + 1, 10000, 10, Side::Buy, OrderType::Limit};
            while (!q.try_push(o)) {
                std::this_thread::yield();
            }
        }
    });

    std::size_t popped = 0;
    std::uint64_t sink = 0;
    std::thread consumer([&]() {
        Order o{};
        while (popped < count) {
            if (q.try_pop(o)) {
                sink += o.id;
                ++popped;
            }
        }
    });

    producer.join();
    consumer.join();
    const auto t1 = Clock::now();
    do_not_optimize(sink);

    return static_cast<double>(count) / std::chrono::duration<double>(t1 - t0).count();
}

double bench_pipeline(const std::vector<WorkloadOp>& ops) {
    std::vector<OrderCommand> cmds;
    cmds.reserve(ops.size());
    for (const auto& op : ops) {
        OrderCommand::Action act = OrderCommand::Action::Add;
        if (op.kind == WorkloadOp::Kind::Cancel) {
            act = OrderCommand::Action::Cancel;
        } else if (op.kind == WorkloadOp::Kind::Modify) {
            act = OrderCommand::Action::Modify;
        }
        cmds.push_back(OrderCommand{op.order, act});
    }

    MatchingPipeline<65536> pipeline(ops.size() + 1024);
    const auto t0 = Clock::now();
    for (const auto& cmd : cmds) {
        pipeline.submit(cmd);
    }
    pipeline.stop_and_join();
    const auto t1 = Clock::now();

    do_not_optimize(pipeline.total_trades());
    return static_cast<double>(cmds.size()) / std::chrono::duration<double>(t1 - t0).count();
}

void print_book_stats(const std::string& label, const LatencyStats& s) {
    std::cout << std::left << std::setw(34) << label
              << std::right << std::setw(12) << std::fixed << std::setprecision(0) << s.ops_per_sec << " ops/s"
              << " | mean: " << std::setw(6) << std::setprecision(0) << s.mean_ns << " ns"
              << " | p50: " << std::setw(5) << s.p50_ns << " ns"
              << " | p95: " << std::setw(5) << s.p95_ns << " ns"
              << " | p99: " << std::setw(6) << s.p99_ns << " ns"
              << " | p99.9: " << std::setw(6) << s.p999_ns << " ns\n";
}

}  // namespace

int main() {
    constexpr std::size_t kTotalOps = 250000;
    constexpr std::size_t kWarmupOps = 25000;
    constexpr std::size_t kQueueMsgs = 2000000;

    std::cout << "Generating " << kTotalOps << " mixed order-flow ops (60% Add/IOC, 25% Cancel, 15% Modify)...\n";
    const auto ops = generate_mixed_workload(kTotalOps, 42ULL);

    const auto stl_stats = bench_book<OrderBook>(ops, kWarmupOps);
    const auto fast_stats = bench_book<FastOrderBook>(ops, kWarmupOps);

    std::cout << "\n=== Order Book Engine Comparison ===\n";
    print_book_stats("Baseline STL (map+list+umap)", stl_stats);
    print_book_stats("FastOrderBook (Pool+FlatMap+Vec)", fast_stats);

    std::cout << std::fixed << std::setprecision(2)
              << "\nSpeedup (Throughput): " << (fast_stats.ops_per_sec / stl_stats.ops_per_sec) << "x"
              << " | Mean Latency Reduction: "
              << (100.0 * (stl_stats.mean_ns - fast_stats.mean_ns) / stl_stats.mean_ns) << "%"
              << " | p99 Reduction: "
              << (100.0 * (stl_stats.p99_ns - fast_stats.p99_ns) / stl_stats.p99_ns) << "%\n";

    std::cout << "\n=== Lock-Free SPSC Queue vs Mutex Queue (" << kQueueMsgs << " msgs) ===\n";
    const double mutex_ops = bench_mutex_queue(kQueueMsgs);
    const double spsc_ops = bench_spsc_queue(kQueueMsgs);
    std::cout << std::setprecision(0)
              << "std::mutex + std::queue : " << mutex_ops << " msgs/s\n"
              << "Lock-Free SPSCRingBuffer: " << spsc_ops << " msgs/s ("
              << std::setprecision(2) << (spsc_ops / mutex_ops) << "x faster)\n";

    std::cout << "\n=== End-to-End 2-Thread Lock-Free MatchingPipeline ===\n";
    const double pipe_ops = bench_pipeline(ops);
    std::cout << std::setprecision(0)
              << "2-Thread Pipeline Throughput: " << pipe_ops << " orders/s\n";

    return 0;
}
