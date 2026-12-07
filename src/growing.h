// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// lagbgone, the core: the growing table and the growing array, for what the game makes with no count its code fixes
// (core.h includes this, so every part has them). Their memory grows on demand through std::malloc and std::free and
// is given back by release(). An object of either at file level is all zero until its first insert or push: it needs
// no constructor at load and no destructor at unload. One thread at a time: there are no locks.
#ifndef LAGB_GROWING_H
#define LAGB_GROWING_H
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <new>
#include <type_traits>

namespace {
// A table keyed by an address (a buffer, a probe state, a mesh resource) or another pointer-sized integer (a shader
// handle): open addressing with linear probing over a power-of-two count of slots, the key's home slot the top bits of
// the key times a constant. Key 0 is never stored: find(0) and insert(0) give null. The table is at most half full: an
// insert that would pass that first doubles the slots. grow_ahead, called once a frame outside the draw hooks, doubles
// them when more than a quarter are full, so an insert inside a hook almost never has to.
// ENTRIES MOVE. A doubling copies every entry into a new block and frees the old one; erase moves the entries after the
// erased one back along their probe path (backward-shift deletion: no tombstones, lookups stay short); release frees
// them. A pointer that find or insert gave is good until the next insert, erase, grow_ahead or release of the same
// table: nobody keeps one across them. Keep the key and find the entry again.
template <typename Value> struct GrowingTable {
    static_assert(std::is_trivially_copyable<Value>::value, "the table moves its values with memcpy");
    static_assert(alignof(Value) <= 2 * sizeof(void*), "malloc's blocks are aligned for no more than this");
    // the key's entry, or null; never allocates, never moves an entry
    __attribute__((always_inline)) Value* find(std::uintptr_t key) {
        Slot* slot = slot_of(key);
        return slot ? &slot->value : nullptr;
    }
    // the key's entry, made value-initialized when absent; null for key 0, and when the doubling it needed could get no
    // memory (counted in failed_inserts; the table is then unchanged)
    Value* insert(std::uintptr_t key) {
        if (!key) {
            return nullptr;
        }
        if (Value* found = find(key)) {
            return found;
        }
        if ((count_ + 1) * 2 > capacity_ && !grow()) {
            ++failed_inserts;
            return nullptr;
        }
        Slot* slot = empty_slot(key);
        slot->key = key;
        ++count_;
        return ::new (static_cast<void*>(&slot->value)) Value();
    }
    // whether the key had an entry; it is removed, and the entries after it on its probe path move back
    bool erase(std::uintptr_t key) {
        Slot* slot = slot_of(key);
        if (!slot) {
            return false;
        }
        const std::size_t mask = capacity_ - 1;
        std::size_t hole = static_cast<std::size_t>(slot - slots_);
        for (std::size_t next = (hole + 1) & mask; slots_[next].key; next = (next + 1) & mask) {
            // an entry fills the hole when the hole lies on its path: from its home slot up to where it is
            if (((next - home(slots_[next].key)) & mask) >= ((next - hole) & mask)) {
                std::memcpy(static_cast<void*>(&slots_[hole]), &slots_[next], sizeof(Slot));
                hole = next;
            }
        }
        slots_[hole].key = 0;
        --count_;
        return true;
    }
    // at a safe point, once a frame outside the draw hooks: the slots doubled when more than a quarter are full; false
    // when that doubling could get no memory (the table is then unchanged)
    bool grow_ahead() {
        return count_ * 4 <= capacity_ || grow();
    }
    // every entry, in no order, as visit(key, value); visit must not insert or erase
    template <typename Visit> void walk(Visit visit) {
        for (std::size_t index = 0; index < capacity_; ++index) {
            if (slots_[index].key) {
                visit(slots_[index].key, slots_[index].value);
            }
        }
    }
    std::size_t count() const {
        return count_;
    }
    std::size_t capacity() const {
        return capacity_;
    }
    // every entry dropped and the memory given back, the table as new; the counters are kept
    void release() {
        std::free(slots_);
        slots_ = nullptr;
        capacity_ = count_ = 0;
    }
    // the doublings done, and the inserts refused because memory could not be had
    unsigned int grows = 0;
    unsigned int failed_inserts = 0;
    // the table's own, below: callers use what is above
    private:
    struct Slot {
        std::uintptr_t key;  // 0: the slot is empty
        Value value;
    };
    // the key's multiplier: 2 to the key's bit count over the golden ratio (the top bits of 2^64 over it)
    static constexpr std::uintptr_t kMultiplier = 0x9e3779b97f4a7c15ull >> (64 - 8 * sizeof(std::uintptr_t));
    static constexpr unsigned int kFirstBits = 4;  // the first insert makes 16 slots
    Slot* slots_ = nullptr;
    std::size_t capacity_ = 0;
    std::size_t count_ = 0;
    unsigned int shift_ = 0;  // the key's bit count less the capacity's: the home slot is the product's top bits
    std::size_t home(std::uintptr_t key) const {
        return static_cast<std::size_t>((key * kMultiplier) >> shift_);
    }
    // the key's slot, or null
    __attribute__((always_inline)) Slot* slot_of(std::uintptr_t key) {
        if (!count_) {
            return nullptr;
        }
        for (std::size_t index = home(key);; index = (index + 1) & (capacity_ - 1)) {
            if (!slots_[index].key) {
                return nullptr;
            }
            if (slots_[index].key == key) {
                return &slots_[index];
            }
        }
    }
    // the first empty slot on the key's probe path
    Slot* empty_slot(std::uintptr_t key) {
        std::size_t index = home(key);
        while (slots_[index].key) {
            index = (index + 1) & (capacity_ - 1);
        }
        return &slots_[index];
    }
    // the slots doubled (made, at the first insert) and every entry copied to its place among them
    bool grow() {
        if (capacity_ > static_cast<std::size_t>(-1) / 2 / sizeof(Slot)) {
            return false;
        }
        const std::size_t larger = capacity_ ? capacity_ * 2 : std::size_t(1) << kFirstBits;
        Slot* fresh = static_cast<Slot*>(std::malloc(larger * sizeof(Slot)));
        if (!fresh) {
            return false;
        }
        for (std::size_t index = 0; index < larger; ++index) {
            fresh[index].key = 0;
        }
        Slot* old = slots_;
        const std::size_t old_capacity = capacity_;
        shift_ = old_capacity ? shift_ - 1 : sizeof(std::uintptr_t) * 8 - kFirstBits;
        slots_ = fresh;
        capacity_ = larger;
        for (std::size_t index = 0; index < old_capacity; ++index) {
            if (old[index].key) {
                std::memcpy(static_cast<void*>(empty_slot(old[index].key)), &old[index], sizeof(Slot));
            }
        }
        std::free(old);
        ++grows;
        return true;
    }
};

// A growing array, for the scratch of a frame (the records of a batch, a queue emptied at Present): push doubles the
// memory when it is full, clear keeps the memory for the next frame, release gives it back. A doubling copies every
// element into a new block: nobody keeps a pointer into the array across a push or a release.
template <typename Element> struct GrowingArray {
    static_assert(std::is_trivially_copyable<Element>::value, "the array moves its elements with memcpy");
    static_assert(alignof(Element) <= 2 * sizeof(void*), "malloc's blocks are aligned for no more than this");
    // a new last element, value-initialized; null when the doubling it needed could get no memory (the array is then
    // unchanged)
    Element* push() {
        if (count_ == capacity_ && !grow()) {
            return nullptr;
        }
        return ::new (static_cast<void*>(&elements_[count_++])) Element();
    }
    Element& operator[](std::size_t index) {
        return elements_[index];
    }
    std::size_t count() const {
        return count_;
    }
    // every element dropped; the memory is kept for the next frame
    void clear() {
        count_ = 0;
    }
    // every element dropped and the memory given back, the array as new
    void release() {
        std::free(elements_);
        elements_ = nullptr;
        count_ = capacity_ = 0;
    }
    // the array's own, below: callers use what is above
    private:
    static constexpr std::size_t kFirstElements = 16;  // the first push makes room for this many
    Element* elements_ = nullptr;
    std::size_t count_ = 0;
    std::size_t capacity_ = 0;
    // the memory doubled (made, at the first push), the elements copied into it
    bool grow() {
        if (capacity_ > static_cast<std::size_t>(-1) / 2 / sizeof(Element)) {
            return false;
        }
        const std::size_t larger = capacity_ ? capacity_ * 2 : kFirstElements;
        Element* fresh = static_cast<Element*>(std::malloc(larger * sizeof(Element)));
        if (!fresh) {
            return false;
        }
        if (count_) {
            std::memcpy(static_cast<void*>(fresh), elements_, count_ * sizeof(Element));
        }
        std::free(elements_);
        elements_ = fresh;
        capacity_ = larger;
        return true;
    }
};
}  // namespace
#endif
