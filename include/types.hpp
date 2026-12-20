#pragma once

#include <cstddef>
#include <cstdint>

using Order_id = std::uint64_t;
using Price = std::int64_t;
using Quantity = std::uint64_t;

// Apple Silicon uses 128-byte cache lines; x86-64 uses 64-byte cache lines.
#if defined(__APPLE__) && defined(__aarch64__)
inline constexpr std::size_t kCacheLineSize = 128;
#else
inline constexpr std::size_t kCacheLineSize = 64;
#endif

enum class Side : std::uint8_t {
    Buy,
    Sell
};

enum class OrderType : std::uint8_t {
    Limit,   // Matches up to limit price; unfilled remainder rests in book
    Market,  // Matches best available prices; unfilled remainder is discarded
    IOC      // Immediate-Or-Cancel: matches up to limit price; remainder discarded
};

// Ordered largest-to-smallest to minimize struct padding (fits 2-4x per cache line).
struct Order {
    Order_id id;
    Price price;
    Quantity quantity;
    Side side;
    OrderType type;
};

static_assert(sizeof(Order) == 32, "Order should stay compact at 32 bytes");

// Execution receipt produced whenever an incoming order matches a resting order.
struct Trade {
    Order_id buy_order_id;
    Order_id sell_order_id;
    Price price;
    Quantity quantity;
};

static_assert(sizeof(Trade) == 32, "Trade should stay compact at 32 bytes");
