#include "test_framework.hpp"

#include <cstdint>
#include <random>
#include <thread>
#include <unordered_set>
#include <vector>

#include "fast_order_book.hpp"
#include "flat_hash_map.hpp"
#include "matching_pipeline.hpp"
#include "object_pool.hpp"
#include "order_book.hpp"
#include "spsc_queue.hpp"

namespace {

template <typename Book>
void run_core_order_book_suite() {
    // 1. Exact Limit match leaves book empty
    {
        Book book;
        ASSERT_TRUE(book.add_order(Order{1, 100, 10, Side::Sell, OrderType::Limit}).empty());
        auto trades = book.add_order(Order{2, 100, 10, Side::Buy, OrderType::Limit});
        ASSERT_EQ(trades.size(), 1U);
        ASSERT_EQ(trades[0].buy_order_id, 2U);
        ASSERT_EQ(trades[0].sell_order_id, 1U);
        ASSERT_EQ(trades[0].price, 100);
        ASSERT_EQ(trades[0].quantity, 10U);
        ASSERT_EQ(book.order_count(), 0U);
        ASSERT_FALSE(book.best_bid().has_value());
        ASSERT_FALSE(book.best_ask().has_value());
    }

    // 2. Partial fill rests remaining quantity on book
    {
        Book book;
        book.add_order(Order{1, 105, 4, Side::Sell, OrderType::Limit});
        auto trades = book.add_order(Order{2, 105, 10, Side::Buy, OrderType::Limit});
        ASSERT_EQ(trades.size(), 1U);
        ASSERT_EQ(trades[0].quantity, 4U);
        ASSERT_EQ(book.order_count(), 1U);
        ASSERT_TRUE(book.best_bid().has_value());
        ASSERT_EQ(book.best_bid().value(), 105);
        ASSERT_FALSE(book.best_ask().has_value());
    }

    // 3. Price-Time Priority (FIFO) at same price level
    {
        Book book;
        book.add_order(Order{1, 100, 5, Side::Sell, OrderType::Limit});
        book.add_order(Order{2, 100, 5, Side::Sell, OrderType::Limit});
        auto trades = book.add_order(Order{3, 100, 7, Side::Buy, OrderType::Limit});
        ASSERT_EQ(trades.size(), 2U);
        ASSERT_EQ(trades[0].sell_order_id, 1U);
        ASSERT_EQ(trades[0].quantity, 5U);
        ASSERT_EQ(trades[1].sell_order_id, 2U);
        ASSERT_EQ(trades[1].quantity, 2U);
        ASSERT_EQ(book.order_count(), 1U);
        ASSERT_FALSE(book.cancel_order(1));
        ASSERT_TRUE(book.cancel_order(2));
        ASSERT_EQ(book.order_count(), 0U);
    }

    // 4. Multi-level sweep executes in best-price-first order
    {
        Book book;
        book.add_order(Order{1, 102, 5, Side::Sell, OrderType::Limit});
        book.add_order(Order{2, 100, 5, Side::Sell, OrderType::Limit});
        book.add_order(Order{3, 101, 5, Side::Sell, OrderType::Limit});

        auto trades = book.add_order(Order{4, 102, 12, Side::Buy, OrderType::Limit});
        ASSERT_EQ(trades.size(), 3U);
        ASSERT_EQ(trades[0].price, 100);
        ASSERT_EQ(trades[0].quantity, 5U);
        ASSERT_EQ(trades[1].price, 101);
        ASSERT_EQ(trades[1].quantity, 5U);
        ASSERT_EQ(trades[2].price, 102);
        ASSERT_EQ(trades[2].quantity, 2U);
        ASSERT_EQ(book.best_ask().value(), 102);
        ASSERT_EQ(book.order_count(), 1U);
    }

    // 5. Market and IOC orders never rest unfilled remainder
    {
        Book book;
        book.add_order(Order{1, 100, 5, Side::Sell, OrderType::Limit});
        auto mkt_trades = book.add_order(Order{2, 0, 20, Side::Buy, OrderType::Market});
        ASSERT_EQ(mkt_trades.size(), 1U);
        ASSERT_EQ(mkt_trades[0].quantity, 5U);
        ASSERT_EQ(book.order_count(), 0U);

        book.add_order(Order{3, 105, 5, Side::Sell, OrderType::Limit});
        auto ioc_trades = book.add_order(Order{4, 100, 5, Side::Buy, OrderType::IOC});
        ASSERT_TRUE(ioc_trades.empty());
        ASSERT_EQ(book.order_count(), 1U);
    }

    // 6. Modify order: qty shrink preserves FIFO; price change loses FIFO
    {
        Book book;
        book.add_order(Order{1, 100, 10, Side::Sell, OrderType::Limit});
        book.add_order(Order{2, 100, 10, Side::Sell, OrderType::Limit});

        // Shrink order 1 in-place -> still ahead of order 2
        ASSERT_TRUE(book.modify_order(1, 100, 4).empty());
        auto t1 = book.add_order(Order{3, 100, 4, Side::Buy, OrderType::Limit});
        ASSERT_EQ(t1.size(), 1U);
        ASSERT_EQ(t1[0].sell_order_id, 1U);

        // Increase quantity on order 2 after adding order 4 -> order 2 moves behind order 4
        book.add_order(Order{4, 100, 5, Side::Sell, OrderType::Limit});
        ASSERT_TRUE(book.modify_order(2, 100, 15).empty());
        auto t2 = book.add_order(Order{5, 100, 5, Side::Buy, OrderType::Limit});
        ASSERT_EQ(t2.size(), 1U);
        ASSERT_EQ(t2[0].sell_order_id, 4U);
    }

    // 7. Invalid / duplicate order guards
    {
        Book book;
        ASSERT_TRUE(book.add_order(Order{1, 100, 0, Side::Buy, OrderType::Limit}).empty());
        ASSERT_TRUE(book.add_order(Order{1, -5, 10, Side::Buy, OrderType::Limit}).empty());
        ASSERT_TRUE(book.add_order(Order{1, 100, 10, Side::Buy, OrderType::Limit}).empty());
        ASSERT_TRUE(book.add_order(Order{1, 100, 10, Side::Buy, OrderType::Limit}).empty());  // Dup ID
        ASSERT_EQ(book.order_count(), 1U);
        ASSERT_TRUE(book.spread() == std::nullopt);
    }
}

void assert_trades_equal(const std::vector<Trade>& a, const std::vector<Trade>& b) {
    ASSERT_EQ(a.size(), b.size());
    for (std::size_t i = 0; i < a.size(); ++i) {
        ASSERT_EQ(a[i].buy_order_id, b[i].buy_order_id);
        ASSERT_EQ(a[i].sell_order_id, b[i].sell_order_id);
        ASSERT_EQ(a[i].price, b[i].price);
        ASSERT_EQ(a[i].quantity, b[i].quantity);
    }
}

}  // namespace

TEST_CASE(ReferenceOrderBookCore) {
    run_core_order_book_suite<OrderBook>();
}

TEST_CASE(FastOrderBookCore) {
    run_core_order_book_suite<FastOrderBook>();
}

TEST_CASE(ObjectPoolLifecycle) {
    ObjectPool<int> pool(4);
    ASSERT_EQ(pool.capacity(), 4U);
    ASSERT_EQ(pool.active_count(), 0U);

    auto a = pool.allocate();
    auto b = pool.allocate();
    auto c = pool.allocate();
    auto d = pool.allocate();
    ASSERT_TRUE(a != kNullIndex && b != kNullIndex && c != kNullIndex && d != kNullIndex);
    ASSERT_EQ(pool.allocate(), kNullIndex);
    ASSERT_EQ(pool.active_count(), 4U);

    pool[b] = 42;
    ASSERT_EQ(pool[b], 42);
    pool.deallocate(b);
    ASSERT_EQ(pool.active_count(), 3U);

    auto reused = pool.allocate();
    ASSERT_EQ(reused, b);
}

TEST_CASE(FlatHashMapTombstoneChurn) {
    FlatHashMap<std::uint32_t> map(32);
    std::unordered_set<std::uint64_t> active;

    for (std::uint64_t i = 1; i <= 5000; ++i) {
        ASSERT_TRUE(map.insert(i * 13, static_cast<std::uint32_t>(i)));
        active.insert(i * 13);
    }
    ASSERT_EQ(map.size(), 5000U);

    for (std::uint64_t i = 1; i <= 4500; ++i) {
        ASSERT_TRUE(map.erase(i * 13));
        active.erase(i * 13);
    }
    ASSERT_EQ(map.size(), 500U);

    for (std::uint64_t i = 5001; i <= 9000; ++i) {
        ASSERT_TRUE(map.insert(i * 13, static_cast<std::uint32_t>(i)));
        active.insert(i * 13);
    }

    ASSERT_EQ(map.size(), active.size());
    for (std::uint64_t k : active) {
        ASSERT_TRUE(map.find(k) != nullptr);
    }
    ASSERT_TRUE(map.find(13) == nullptr);
}

TEST_CASE(DifferentialFuzzOrderBookVsFastOrderBook) {
    OrderBook ref_book;
    FastOrderBook fast_book(100000);

    std::mt19937_64 rng(20261214ULL);
    std::uniform_int_distribution<int> op_dist(0, 99);
    std::uniform_int_distribution<Price> price_dist(90, 110);
    std::uniform_int_distribution<Quantity> qty_dist(1, 25);
    std::uniform_int_distribution<int> side_dist(0, 1);

    std::vector<Order_id> live_ids;
    Order_id next_id = 1;

    for (int step = 0; step < 50000; ++step) {
        const int op = op_dist(rng);
        if (op < 60 || live_ids.empty()) {
            const Side side = (side_dist(rng) == 0) ? Side::Buy : Side::Sell;
            OrderType type = OrderType::Limit;
            if (op >= 50 && op < 55) {
                type = OrderType::Market;
            } else if (op >= 55) {
                type = OrderType::IOC;
            }
            const Price price = (type == OrderType::Market) ? 0 : price_dist(rng);
            const Order order{next_id++, price, qty_dist(rng), side, type};

            const auto ref_trades = ref_book.add_order(order);
            const auto fast_trades = fast_book.add_order(order);
            assert_trades_equal(ref_trades, fast_trades);
            if (type == OrderType::Limit) {
                live_ids.push_back(order.id);
            }
        } else if (op < 85) {
            const std::size_t idx = rng() % live_ids.size();
            const Order_id id = live_ids[idx];
            live_ids[idx] = live_ids.back();
            live_ids.pop_back();

            ASSERT_EQ(ref_book.cancel_order(id), fast_book.cancel_order(id));
        } else {
            const std::size_t idx = rng() % live_ids.size();
            const Order_id id = live_ids[idx];
            const Price new_price = price_dist(rng);
            const Quantity new_qty = qty_dist(rng);

            const auto ref_trades = ref_book.modify_order(id, new_price, new_qty);
            const auto fast_trades = fast_book.modify_order(id, new_price, new_qty);
            assert_trades_equal(ref_trades, fast_trades);
        }

        ASSERT_EQ(ref_book.order_count(), fast_book.order_count());
        ASSERT_TRUE(ref_book.best_bid() == fast_book.best_bid());
        ASSERT_TRUE(ref_book.best_ask() == fast_book.best_ask());
        ASSERT_TRUE(ref_book.spread() == fast_book.spread());
    }
}

TEST_CASE(SPSCRingBufferConcurrencyStress) {
    constexpr std::uint64_t kCount = 500000;
    SPSCRingBuffer<std::uint64_t, 4096> queue;

    std::thread producer([&]() {
        for (std::uint64_t i = 0; i < kCount; ++i) {
            while (!queue.try_push(i)) {
                std::this_thread::yield();
            }
        }
    });

    std::uint64_t expected = 0;
    std::thread consumer([&]() {
        std::uint64_t val = 0;
        while (expected < kCount) {
            if (queue.try_pop(val)) {
                if (val != expected) {
                    std::abort();
                }
                ++expected;
            } else {
                std::this_thread::yield();
            }
        }
    });

    producer.join();
    consumer.join();
    ASSERT_EQ(expected, kCount);
    ASSERT_TRUE(queue.empty());
}

TEST_CASE(MatchingPipelineEndToEndParity) {
    std::mt19937_64 rng(99991ULL);
    std::uniform_int_distribution<Price> price_dist(95, 105);
    std::uniform_int_distribution<Quantity> qty_dist(1, 20);
    std::uniform_int_distribution<int> side_dist(0, 1);
    std::uniform_int_distribution<int> action_dist(0, 99);

    std::vector<OrderCommand> commands;
    commands.reserve(30000);
    Order_id next_id = 1;

    for (int i = 0; i < 30000; ++i) {
        const int act = action_dist(rng);
        if (act < 75 || next_id < 10) {
            const Side s = (side_dist(rng) == 0) ? Side::Buy : Side::Sell;
            commands.push_back(OrderCommand{
                Order{next_id++, price_dist(rng), qty_dist(rng), s, OrderType::Limit},
                OrderCommand::Action::Add});
        } else if (act < 90) {
            const Order_id cancel_id = (rng() % (next_id - 1)) + 1;
            commands.push_back(OrderCommand{
                Order{cancel_id, 0, 0, Side::Buy, OrderType::Limit},
                OrderCommand::Action::Cancel});
        } else {
            const Order_id mod_id = (rng() % (next_id - 1)) + 1;
            commands.push_back(OrderCommand{
                Order{mod_id, price_dist(rng), qty_dist(rng), Side::Buy, OrderType::Limit},
                OrderCommand::Action::Modify});
        }
    }

    OrderBook ref_book;
    std::size_t ref_trades = 0;
    for (const auto& cmd : commands) {
        if (cmd.action == OrderCommand::Action::Add) {
            ref_trades += ref_book.add_order(cmd.order).size();
        } else if (cmd.action == OrderCommand::Action::Cancel) {
            ref_book.cancel_order(cmd.order.id);
        } else if (cmd.action == OrderCommand::Action::Modify) {
            ref_trades += ref_book.modify_order(cmd.order.id, cmd.order.price, cmd.order.quantity).size();
        }
    }

    MatchingPipeline<8192> pipeline(100000);
    for (const auto& cmd : commands) {
        pipeline.submit(cmd);
    }
    pipeline.stop_and_join();

    ASSERT_EQ(pipeline.processed_commands(), commands.size());
    ASSERT_EQ(pipeline.total_trades(), ref_trades);
    ASSERT_EQ(pipeline.book().order_count(), ref_book.order_count());
    ASSERT_TRUE(pipeline.book().best_bid() == ref_book.best_bid());
    ASSERT_TRUE(pipeline.book().best_ask() == ref_book.best_ask());
}

int main() {
    return ::test_fw::run_all();
}
