#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

// Cache-friendly open-addressing hash map (linear probing) for integer keys.
// Avoids std::unordered_map's per-entry heap allocations and pointer chasing.
template <typename Value>
class FlatHashMap {
public:
    explicit FlatHashMap(std::size_t min_capacity = 1024) {
        std::size_t cap = 16;
        while (cap < min_capacity) {
            cap <<= 1;
        }
        slots_.resize(cap);
        mask_ = cap - 1;
    }

    bool contains(std::uint64_t key) const noexcept {
        return find_slot(key) != kInvalidSlot;
    }

    Value* find(std::uint64_t key) noexcept {
        const std::size_t idx = find_slot(key);
        return (idx == kInvalidSlot) ? nullptr : &slots_[idx].value;
    }

    const Value* find(std::uint64_t key) const noexcept {
        const std::size_t idx = find_slot(key);
        return (idx == kInvalidSlot) ? nullptr : &slots_[idx].value;
    }

    bool insert(std::uint64_t key, const Value& value) {
        maybe_rehash();
        std::size_t idx = hash_key(key) & mask_;
        std::size_t first_tombstone = kInvalidSlot;

        while (true) {
            Slot& slot = slots_[idx];
            if (slot.state == State::Empty) {
                const std::size_t target = (first_tombstone != kInvalidSlot) ? first_tombstone : idx;
                if (slots_[target].state == State::Tombstone) {
                    --tombstones_;
                }
                slots_[target] = Slot{key, value, State::Occupied};
                ++size_;
                return true;
            }
            if (slot.state == State::Occupied && slot.key == key) {
                slot.value = value;
                return false;
            }
            if (slot.state == State::Tombstone && first_tombstone == kInvalidSlot) {
                first_tombstone = idx;
            }
            idx = (idx + 1) & mask_;
        }
    }

    bool erase(std::uint64_t key) noexcept {
        const std::size_t idx = find_slot(key);
        if (idx == kInvalidSlot) {
            return false;
        }
        slots_[idx].state = State::Tombstone;
        --size_;
        ++tombstones_;
        return true;
    }

    std::size_t size() const noexcept { return size_; }

private:
    enum class State : std::uint8_t { Empty, Occupied, Tombstone };

    struct Slot {
        std::uint64_t key = 0;
        Value value{};
        State state = State::Empty;
    };

    static constexpr std::size_t kInvalidSlot = ~std::size_t{0};

    // SplitMix64 mixer prevents clustering on sequential Order_ids.
    static std::size_t hash_key(std::uint64_t x) noexcept {
        x += 0x9e3779b97f4a7c15ULL;
        x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
        x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
        return static_cast<std::size_t>(x ^ (x >> 31));
    }

    std::size_t find_slot(std::uint64_t key) const noexcept {
        std::size_t idx = hash_key(key) & mask_;
        while (true) {
            const Slot& slot = slots_[idx];
            if (slot.state == State::Empty) {
                return kInvalidSlot;
            }
            if (slot.state == State::Occupied && slot.key == key) {
                return idx;
            }
            idx = (idx + 1) & mask_;
        }
    }

    void maybe_rehash() {
        const std::size_t cap = slots_.size();
        // Keep >= 30% empty slots; if tombstones dominate, rehash in-place without growing.
        if ((size_ + tombstones_) * 10 >= cap * 7) {
            const std::size_t next_cap = (size_ * 10 >= cap * 5) ? (cap * 2) : cap;
            rehash(next_cap);
        }
    }

    void rehash(std::size_t new_cap) {
        std::vector<Slot> old_slots = std::move(slots_);
        slots_.assign(new_cap, Slot{});
        mask_ = new_cap - 1;
        size_ = 0;
        tombstones_ = 0;

        for (const Slot& slot : old_slots) {
            if (slot.state == State::Occupied) {
                insert(slot.key, slot.value);
            }
        }
    }

    std::vector<Slot> slots_;
    std::size_t mask_ = 0;
    std::size_t size_ = 0;
    std::size_t tombstones_ = 0;
};
