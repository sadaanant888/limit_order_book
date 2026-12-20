#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <type_traits>

#include "types.hpp"

// Lock-free Single-Producer Single-Consumer (SPSC) bounded ring buffer.
// Uses cache-line padding to prevent false sharing and local index caching
// to minimize cross-core atomic acquire loads.
template <typename T, std::size_t Capacity>
class SPSCRingBuffer {
    static_assert(Capacity >= 2 && (Capacity & (Capacity - 1)) == 0,
                  "Capacity must be a power of 2 >= 2");
    static_assert(std::is_trivially_copyable_v<T>,
                  "SPSCRingBuffer requires trivially copyable items");

public:
    bool try_push(const T& item) noexcept {
        const std::size_t tail = tail_.load(std::memory_order_relaxed);
        const std::size_t next_tail = (tail + 1) & kMask;

        if (next_tail == cached_head_) {
            cached_head_ = head_.load(std::memory_order_acquire);
            if (next_tail == cached_head_) {
                return false;  // Full
            }
        }

        buffer_[tail] = item;
        tail_.store(next_tail, std::memory_order_release);
        return true;
    }

    bool try_pop(T& out) noexcept {
        const std::size_t head = head_.load(std::memory_order_relaxed);

        if (head == cached_tail_) {
            cached_tail_ = tail_.load(std::memory_order_acquire);
            if (head == cached_tail_) {
                return false;  // Empty
            }
        }

        out = buffer_[head];
        head_.store((head + 1) & kMask, std::memory_order_release);
        return true;
    }

    bool empty() const noexcept {
        return head_.load(std::memory_order_acquire) == tail_.load(std::memory_order_acquire);
    }

    static constexpr std::size_t capacity() noexcept { return Capacity - 1; }

private:
    static constexpr std::size_t kMask = Capacity - 1;

    // Producer-owned cache line
    alignas(kCacheLineSize) std::atomic<std::size_t> tail_{0};
    std::size_t cached_head_{0};

    // Consumer-owned cache line
    alignas(kCacheLineSize) std::atomic<std::size_t> head_{0};
    std::size_t cached_tail_{0};

    // Ring storage on separate cache line(s)
    alignas(kCacheLineSize) std::array<T, Capacity> buffer_{};
};
