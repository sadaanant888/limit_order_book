#include <iostream>

#include "fast_order_book.hpp"
#include "matching_pipeline.hpp"
#include "order_book.hpp"

int main() {
    std::cout << "sizeof(Order): " << sizeof(Order) << " bytes\n";
    std::cout << "sizeof(Trade): " << sizeof(Trade) << " bytes\n";
    std::cout << "Cache Line Size: " << kCacheLineSize << " bytes\n\n";

    // Demo on FastOrderBook (zero hot-path heap allocations)
    FastOrderBook book;
    book.add_order(Order{1, 100, 10, Side::Sell, OrderType::Limit});
    book.add_order(Order{2, 102, 5, Side::Sell, OrderType::Limit});

    std::cout << "Best Ask before sweep: " << book.best_ask().value() << "\n";
    std::cout << "Active orders: " << book.order_count() << "\n\n";

    auto trades = book.add_order(Order{3, 102, 12, Side::Buy, OrderType::Limit});
    std::cout << "Trades executed: " << trades.size() << "\n";
    for (const auto& t : trades) {
        std::cout << "  Buy#" << t.buy_order_id
                  << " matched Sell#" << t.sell_order_id
                  << " | Price: " << t.price
                  << " | Qty: " << t.quantity << "\n";
    }

    std::cout << "\nRemaining orders: " << book.order_count() << "\n";
    if (book.best_ask().has_value()) {
        std::cout << "Best Ask now: " << book.best_ask().value() << "\n";
    }

    book.cancel_order(2);
    std::cout << "Orders after cancelling #2: " << book.order_count() << "\n\n";

    // Demo on 2-Thread Lock-Free MatchingPipeline
    MatchingPipeline<1024> pipeline(1024);
    pipeline.submit(OrderCommand{Order{10, 200, 15, Side::Sell, OrderType::Limit}, OrderCommand::Action::Add});
    pipeline.submit(OrderCommand{Order{11, 205, 10, Side::Buy, OrderType::Limit}, OrderCommand::Action::Add});
    pipeline.stop_and_join();

    std::cout << "[Pipeline] Processed: " << pipeline.processed_commands()
              << " commands | Trades: " << pipeline.total_trades()
              << " | Remaining orders: " << pipeline.book().order_count() << "\n";

    return 0;
}
