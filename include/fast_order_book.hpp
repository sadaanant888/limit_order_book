#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "flat_hash_map.hpp"
#include "object_pool.hpp"
#include "types.hpp"

// Low-latency matching engine eliminating hot-path heap allocations:
// 1. Pre-allocated ObjectPool<OrderNode> with 32-bit intrusive doubly-linked lists.
// 2. Contiguous sorted price ladders with best bid/ask kept at .back() for O(1) pop_back.
// 3. Open-addressing FlatHashMap<uint32_t> for O(1) cache-local order lookup/cancel.
class FastOrderBook {
public:
    explicit FastOrderBook(std::size_t max_orders = (1U << 16));

    std::vector<Trade> add_order(const Order& order);
    void add_order(const Order& order, std::vector<Trade>& out_trades);

    bool cancel_order(Order_id order_id);

    std::vector<Trade> modify_order(Order_id order_id, Price new_price, Quantity new_quantity);
    void modify_order(Order_id order_id, Price new_price, Quantity new_quantity, std::vector<Trade>& out_trades);

    std::optional<Price> best_bid() const noexcept;
    std::optional<Price> best_ask() const noexcept;
    std::optional<Price> spread() const noexcept;
    std::size_t order_count() const noexcept;

private:
    struct OrderNode {
        Order order{};
        std::uint32_t prev = kNullIndex;
        std::uint32_t next = kNullIndex;
    };

    struct PriceLevel {
        Price price = 0;
        std::uint32_t head = kNullIndex;
        std::uint32_t tail = kNullIndex;
    };

    // Bids sorted ascending so highest bid is at bids_.back() (O(1) sweep removal).
    // Asks sorted descending so lowest ask is at asks_.back() (O(1) sweep removal).
    std::vector<PriceLevel> bids_;
    std::vector<PriceLevel> asks_;

    ObjectPool<OrderNode> pool_;
    FlatHashMap<std::uint32_t> order_index_;
};
