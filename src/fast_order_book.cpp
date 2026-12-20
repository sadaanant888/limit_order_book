#include "fast_order_book.hpp"

#include <algorithm>

FastOrderBook::FastOrderBook(std::size_t max_orders)
    : pool_(max_orders),
      order_index_(max_orders < 1024 ? 1024 : max_orders * 2) {
    bids_.reserve(4096);
    asks_.reserve(4096);
}

std::optional<Price> FastOrderBook::best_bid() const noexcept {
    if (bids_.empty()) {
        return std::nullopt;
    }
    return bids_.back().price;
}

std::optional<Price> FastOrderBook::best_ask() const noexcept {
    if (asks_.empty()) {
        return std::nullopt;
    }
    return asks_.back().price;
}

std::optional<Price> FastOrderBook::spread() const noexcept {
    if (bids_.empty() || asks_.empty()) {
        return std::nullopt;
    }
    return asks_.back().price - bids_.back().price;
}

std::size_t FastOrderBook::order_count() const noexcept {
    return order_index_.size();
}

std::vector<Trade> FastOrderBook::add_order(const Order& order) {
    std::vector<Trade> trades;
    add_order(order, trades);
    return trades;
}

void FastOrderBook::add_order(const Order& order, std::vector<Trade>& out_trades) {
    out_trades.clear();

    if (order.quantity == 0 || order_index_.contains(order.id)) {
        return;
    }
    if (order.type != OrderType::Market && order.price <= 0) {
        return;
    }

    Order incoming = order;

    auto match_ladder = [&](auto& levels, auto price_matches) {
        while (incoming.quantity > 0 && !levels.empty()) {
            PriceLevel& level = levels.back();
            const Price trade_price = level.price;

            if (incoming.type != OrderType::Market && !price_matches(trade_price)) {
                break;
            }

            while (incoming.quantity > 0 && level.head != kNullIndex) {
                const std::uint32_t resting_idx = level.head;
                OrderNode& resting_node = pool_[resting_idx];
                const Quantity matched = std::min(incoming.quantity, resting_node.order.quantity);

                const Order_id buy_id = (incoming.side == Side::Buy) ? incoming.id : resting_node.order.id;
                const Order_id sell_id = (incoming.side == Side::Buy) ? resting_node.order.id : incoming.id;
                out_trades.push_back(Trade{buy_id, sell_id, trade_price, matched});

                incoming.quantity -= matched;
                resting_node.order.quantity -= matched;

                if (resting_node.order.quantity == 0) {
                    const std::uint32_t next_idx = resting_node.next;
                    order_index_.erase(resting_node.order.id);
                    pool_.deallocate(resting_idx);

                    level.head = next_idx;
                    if (next_idx != kNullIndex) {
                        pool_[next_idx].prev = kNullIndex;
                    } else {
                        level.tail = kNullIndex;
                    }
                }
            }

            if (level.head == kNullIndex) {
                levels.pop_back();
            }
        }
    };

    if (incoming.side == Side::Buy) {
        match_ladder(asks_, [&](Price ask_price) { return ask_price <= incoming.price; });
    } else {
        match_ladder(bids_, [&](Price bid_price) { return bid_price >= incoming.price; });
    }

    if (incoming.quantity > 0 && incoming.type == OrderType::Limit) {
        const std::uint32_t node_idx = pool_.allocate();
        if (node_idx == kNullIndex) {
            return;  // Pool exhausted; safely refuse to corrupt book state
        }

        OrderNode& node = pool_[node_idx];
        node.order = incoming;
        node.prev = kNullIndex;
        node.next = kNullIndex;

        auto append_to_ladder = [&](auto& levels, auto level_before_price) {
            auto it = std::lower_bound(
                levels.begin(), levels.end(), incoming.price,
                [&](const PriceLevel& lvl, Price p) { return level_before_price(lvl.price, p); });

            if (it == levels.end() || it->price != incoming.price) {
                it = levels.insert(it, PriceLevel{incoming.price, kNullIndex, kNullIndex});
            }

            PriceLevel& level = *it;
            if (level.tail == kNullIndex) {
                level.head = node_idx;
                level.tail = node_idx;
            } else {
                pool_[level.tail].next = node_idx;
                node.prev = level.tail;
                level.tail = node_idx;
            }
        };

        if (incoming.side == Side::Buy) {
            append_to_ladder(bids_, [](Price lvl_price, Price p) { return lvl_price < p; });
        } else {
            append_to_ladder(asks_, [](Price lvl_price, Price p) { return lvl_price > p; });
        }

        order_index_.insert(incoming.id, node_idx);
    }
}

bool FastOrderBook::cancel_order(Order_id order_id) {
    const std::uint32_t* found_idx = order_index_.find(order_id);
    if (found_idx == nullptr) {
        return false;
    }

    const std::uint32_t node_idx = *found_idx;
    const OrderNode& node = pool_[node_idx];
    const Side side = node.order.side;
    const Price price = node.order.price;
    const std::uint32_t prev_idx = node.prev;
    const std::uint32_t next_idx = node.next;

    auto unlink_from_ladder = [&](auto& levels, auto level_before_price) {
        auto it = std::lower_bound(
            levels.begin(), levels.end(), price,
            [&](const PriceLevel& lvl, Price p) { return level_before_price(lvl.price, p); });

        if (it == levels.end() || it->price != price) {
            return;
        }

        PriceLevel& level = *it;
        if (prev_idx != kNullIndex) {
            pool_[prev_idx].next = next_idx;
        } else {
            level.head = next_idx;
        }

        if (next_idx != kNullIndex) {
            pool_[next_idx].prev = prev_idx;
        } else {
            level.tail = prev_idx;
        }

        if (level.head == kNullIndex) {
            levels.erase(it);
        }
    };

    if (side == Side::Buy) {
        unlink_from_ladder(bids_, [](Price lvl_price, Price p) { return lvl_price < p; });
    } else {
        unlink_from_ladder(asks_, [](Price lvl_price, Price p) { return lvl_price > p; });
    }

    order_index_.erase(order_id);
    pool_.deallocate(node_idx);
    return true;
}

std::vector<Trade> FastOrderBook::modify_order(Order_id order_id, Price new_price, Quantity new_quantity) {
    std::vector<Trade> trades;
    modify_order(order_id, new_price, new_quantity, trades);
    return trades;
}

void FastOrderBook::modify_order(Order_id order_id,
                                 Price new_price,
                                 Quantity new_quantity,
                                 std::vector<Trade>& out_trades) {
    out_trades.clear();

    const std::uint32_t* found_idx = order_index_.find(order_id);
    if (found_idx == nullptr) {
        return;
    }
    if (new_quantity == 0) {
        cancel_order(order_id);
        return;
    }
    if (new_price <= 0) {
        return;
    }

    OrderNode& node = pool_[*found_idx];
    const Side side = node.order.side;

    if (new_price == node.order.price && new_quantity <= node.order.quantity) {
        node.order.quantity = new_quantity;
        return;
    }

    cancel_order(order_id);
    add_order(Order{order_id, new_price, new_quantity, side, OrderType::Limit}, out_trades);
}
