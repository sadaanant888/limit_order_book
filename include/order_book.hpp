#pragma once

#include <cstddef>
#include <functional>
#include <list>
#include <map>
#include <optional>
#include <unordered_map>
#include <vector>

#include "types.hpp"

// Reference baseline implementation using standard STL containers:
// std::map (price levels) + std::list (FIFO per level) + std::unordered_map (O(1) cancel index).
class OrderBook {
public:
    std::vector<Trade> add_order(const Order& order);
    bool cancel_order(Order_id order_id);
    std::vector<Trade> modify_order(Order_id order_id, Price new_price, Quantity new_quantity);

    std::optional<Price> best_bid() const;
    std::optional<Price> best_ask() const;
    std::optional<Price> spread() const;
    std::size_t order_count() const;

private:
    struct OrderLocation {
        Side side;
        Price price;
        std::list<Order>::iterator iterator;
    };

    using BidBook = std::map<Price, std::list<Order>, std::greater<Price>>;
    using AskBook = std::map<Price, std::list<Order>, std::less<Price>>;

    BidBook bids_;
    AskBook asks_;
    std::unordered_map<Order_id, OrderLocation> order_index_;
};
