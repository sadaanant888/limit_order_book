#include "order_book.hpp"

#include <algorithm>
#include <iterator>

std::optional<Price> OrderBook::best_bid() const {
    if (bids_.empty()) {
        return std::nullopt;
    }
    return bids_.begin()->first;
}

std::optional<Price> OrderBook::best_ask() const {
    if (asks_.empty()) {
        return std::nullopt;
    }
    return asks_.begin()->first;
}

std::optional<Price> OrderBook::spread() const {
    if (bids_.empty() || asks_.empty()) {
        return std::nullopt;
    }
    return asks_.begin()->first - bids_.begin()->first;
}

std::size_t OrderBook::order_count() const {
    return order_index_.size();
}

std::vector<Trade> OrderBook::add_order(const Order& order) {
    if (order.quantity == 0 || order_index_.contains(order.id)) {
        return {};
    }
    if (order.type != OrderType::Market && order.price <= 0) {
        return {};
    }

    Order incoming = order;
    std::vector<Trade> trades;

    auto match_book = [&](auto& book, auto price_matches) {
        while (incoming.quantity > 0 && !book.empty()) {
            auto level_it = book.begin();
            const Price trade_price = level_it->first;

            if (incoming.type != OrderType::Market && !price_matches(trade_price)) {
                break;
            }

            auto& queue = level_it->second;
            while (incoming.quantity > 0 && !queue.empty()) {
                Order& resting = queue.front();
                const Quantity matched = std::min(incoming.quantity, resting.quantity);

                const Order_id buy_id = (incoming.side == Side::Buy) ? incoming.id : resting.id;
                const Order_id sell_id = (incoming.side == Side::Buy) ? resting.id : incoming.id;
                trades.push_back(Trade{buy_id, sell_id, trade_price, matched});

                incoming.quantity -= matched;
                resting.quantity -= matched;

                if (resting.quantity == 0) {
                    order_index_.erase(resting.id);
                    queue.pop_front();
                }
            }

            if (queue.empty()) {
                book.erase(level_it);
            }
        }
    };

    if (incoming.side == Side::Buy) {
        match_book(asks_, [&](Price ask_price) { return ask_price <= incoming.price; });
    } else {
        match_book(bids_, [&](Price bid_price) { return bid_price >= incoming.price; });
    }

    if (incoming.quantity > 0 && incoming.type == OrderType::Limit) {
        auto rest_order = [&](auto& book) {
            auto& queue = book[incoming.price];
            queue.push_back(incoming);
            auto it = std::prev(queue.end());
            order_index_[incoming.id] = OrderLocation{incoming.side, incoming.price, it};
        };

        if (incoming.side == Side::Buy) {
            rest_order(bids_);
        } else {
            rest_order(asks_);
        }
    }

    return trades;
}

bool OrderBook::cancel_order(Order_id order_id) {
    auto it = order_index_.find(order_id);
    if (it == order_index_.end()) {
        return false;
    }

    const OrderLocation loc = it->second;

    auto erase_from_book = [&](auto& book) {
        auto level_it = book.find(loc.price);
        if (level_it == book.end()) {
            return;
        }
        level_it->second.erase(loc.iterator);
        if (level_it->second.empty()) {
            book.erase(level_it);
        }
    };

    if (loc.side == Side::Buy) {
        erase_from_book(bids_);
    } else {
        erase_from_book(asks_);
    }

    order_index_.erase(it);
    return true;
}

std::vector<Trade> OrderBook::modify_order(Order_id order_id, Price new_price, Quantity new_quantity) {
    auto it = order_index_.find(order_id);
    if (it == order_index_.end()) {
        return {};
    }
    if (new_quantity == 0) {
        cancel_order(order_id);
        return {};
    }
    if (new_price <= 0) {
        return {};
    }

    const OrderLocation& loc = it->second;
    const Side side = loc.side;
    Order& existing = *(loc.iterator);

    // Price unchanged and quantity reduced: preserve FIFO time priority in-place.
    if (new_price == loc.price && new_quantity <= existing.quantity) {
        existing.quantity = new_quantity;
        return {};
    }

    // Price change or quantity increase loses time priority: cancel and re-submit.
    cancel_order(order_id);
    return add_order(Order{order_id, new_price, new_quantity, side, OrderType::Limit});
}
