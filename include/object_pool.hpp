#pragma once

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <type_traits>
#include <vector>

inline constexpr std::uint32_t kNullIndex = std::numeric_limits<std::uint32_t>::max();

// Pre-allocated contiguous object pool using 32-bit slot indices instead of 64-bit pointers.
// Guarantees zero heap allocations during allocate()/deallocate() on the hot path.
template <typename T>
class ObjectPool {
    static_assert(std::is_trivially_destructible_v<T>,
                  "ObjectPool requires trivially destructible types for O(1) slot reuse");

public:
    explicit ObjectPool(std::size_t capacity = 1U << 20)
        : slots_(capacity) {
        for (std::size_t i = 0; i + 1 < capacity; ++i) {
            slots_[i].next_free = static_cast<std::uint32_t>(i + 1);
        }
        if (capacity > 0) {
            slots_[capacity - 1].next_free = kNullIndex;
            free_head_ = 0;
        }
    }

    std::uint32_t allocate() noexcept {
        if (free_head_ == kNullIndex) {
            return kNullIndex;
        }
        const std::uint32_t idx = free_head_;
        free_head_ = slots_[idx].next_free;
        ++active_count_;
        return idx;
    }

    void deallocate(std::uint32_t idx) noexcept {
        assert(idx < slots_.size() && "Invalid ObjectPool index");
        slots_[idx].next_free = free_head_;
        free_head_ = idx;
        --active_count_;
    }

    T& operator[](std::uint32_t idx) noexcept {
        assert(idx < slots_.size() && "ObjectPool index out of bounds");
        return slots_[idx].value;
    }

    const T& operator[](std::uint32_t idx) const noexcept {
        assert(idx < slots_.size() && "ObjectPool index out of bounds");
        return slots_[idx].value;
    }

    std::size_t active_count() const noexcept { return active_count_; }
    std::size_t capacity() const noexcept { return slots_.size(); }

private:
    struct Slot {
        T value{};
        std::uint32_t next_free = kNullIndex;
    };

    std::vector<Slot> slots_;
    std::uint32_t free_head_ = kNullIndex;
    std::size_t active_count_ = 0;
};
