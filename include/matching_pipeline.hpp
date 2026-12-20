#pragma once

#include <cstddef>
#include <cstdint>
#include <thread>
#include <vector>

#include "fast_order_book.hpp"
#include "spsc_queue.hpp"
#include "types.hpp"

struct OrderCommand {
    enum class Action : std::uint8_t {
        Add,
        Cancel,
        Modify,
        Shutdown
    };

    Order order{};
    Action action = Action::Add;
};

// Two-thread lock-free matching pipeline:
// Producer thread pushes OrderCommands -> SPSCRingBuffer -> Dedicated matcher thread executes on FastOrderBook.
template <std::size_t QueueCapacity = 65536>
class MatchingPipeline {
public:
    explicit MatchingPipeline(std::size_t max_orders = 1U << 20)
        : book_(max_orders) {
        trade_scratch_.reserve(64);
        worker_ = std::thread(&MatchingPipeline::run_loop, this);
    }

    ~MatchingPipeline() {
        stop_and_join();
    }

    MatchingPipeline(const MatchingPipeline&) = delete;
    MatchingPipeline& operator=(const MatchingPipeline&) = delete;

    void submit(const OrderCommand& cmd) noexcept {
        while (!queue_.try_push(cmd)) {
            std::this_thread::yield();
        }
    }

    bool try_submit(const OrderCommand& cmd) noexcept {
        return queue_.try_push(cmd);
    }

    void stop_and_join() {
        if (stopped_) {
            return;
        }
        submit(OrderCommand{Order{}, OrderCommand::Action::Shutdown});
        if (worker_.joinable()) {
            worker_.join();
        }
        stopped_ = true;
    }

    // Call after stop_and_join() to safely inspect final book state.
    const FastOrderBook& book() const noexcept { return book_; }
    std::size_t processed_commands() const noexcept { return processed_commands_; }
    std::size_t total_trades() const noexcept { return total_trades_; }

private:
    void run_loop() {
        OrderCommand cmd{};
        while (true) {
            if (!queue_.try_pop(cmd)) {
                std::this_thread::yield();
                continue;
            }

            if (cmd.action == OrderCommand::Action::Shutdown) {
                break;
            }

            switch (cmd.action) {
                case OrderCommand::Action::Add:
                    book_.add_order(cmd.order, trade_scratch_);
                    total_trades_ += trade_scratch_.size();
                    break;
                case OrderCommand::Action::Cancel:
                    book_.cancel_order(cmd.order.id);
                    break;
                case OrderCommand::Action::Modify:
                    book_.modify_order(cmd.order.id, cmd.order.price, cmd.order.quantity, trade_scratch_);
                    total_trades_ += trade_scratch_.size();
                    break;
                case OrderCommand::Action::Shutdown:
                    break;
            }
            ++processed_commands_;
        }
    }

    SPSCRingBuffer<OrderCommand, QueueCapacity> queue_;
    FastOrderBook book_;
    std::vector<Trade> trade_scratch_;
    std::size_t processed_commands_ = 0;
    std::size_t total_trades_ = 0;
    std::thread worker_;
    bool stopped_ = false;
};
