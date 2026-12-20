// Buf is the engine's one growable array: malloc and realloc underneath, a
// growth that cannot be had answered as Status::OOM with the array left as
// it was, and an all zero Buf a valid empty one, so a struct holding Bufs can
// come from calloc. It holds trivially copyable elements only, moved by
// memcpy the way the C runtime's tables are
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <type_traits>

#include "status.hpp"

namespace geas::rt {

// The first capacity of a table that grows by doubling, the C runtime's
// GEAS_TABLE_FIRST_CAP
inline constexpr size_t tableFirstCap = 16;

// Grows a malloc'd table of elem byte entries so it holds need of them,
// doubling from tableFirstCap. OOM on an overflowing size or a failed
// realloc, the table left as it was
inline Status tableGrow(void** base, size_t* cap, size_t need, size_t elem) {
    if (need <= *cap) return Status::Ok;
    size_t grown = *cap ? *cap : tableFirstCap;
    while (grown < need) {
        if (grown > SIZE_MAX / 2) return Status::OOM;
        grown *= 2;
    }
    if (grown > SIZE_MAX / elem) return Status::OOM;
    void* table = realloc(*base, grown * elem);
    if (!table) return Status::OOM;
    *base = table;
    *cap = grown;
    return Status::Ok;
}

template <class T>
class Buf {
    static_assert(std::is_trivially_copyable_v<T>, "Buf moves its elements by memcpy");

public:
    size_t size() const { return len_; }
    size_t capacity() const { return cap_; }
    bool isEmpty() const { return len_ == 0; }
    T* data() { return items_; }
    const T* data() const { return items_; }
    T& operator[](size_t i) { return items_[i]; }
    const T& operator[](size_t i) const { return items_[i]; }
    T* begin() { return items_; }
    T* end() { return items_ + len_; }
    const T* begin() const { return items_; }
    const T* end() const { return items_ + len_; }

    // Room for need elements in all
    Status reserve(size_t need) {
        void* base = items_;
        Status st = tableGrow(&base, &cap_, need, sizeof(T));
        items_ = static_cast<T*>(base);
        return st;
    }

    Status push(const T& item) {
        if (len_ == SIZE_MAX) return Status::OOM;
        Status st = reserve(len_ + 1);
        if (st != Status::Ok) return st;
        items_[len_++] = item;
        return Status::Ok;
    }

    // Puts item at pos, shifting the tail up one
    Status insert(size_t pos, const T& item) {
        Status st = push(item);
        if (st != Status::Ok) return st;
        memmove(items_ + pos + 1, items_ + pos, (len_ - 1 - pos) * sizeof(T));
        items_[pos] = item;
        return Status::Ok;
    }

    // Takes the element at pos out, the last one moving into its place
    void swapRemove(size_t pos) {
        items_[pos] = items_[len_ - 1];
        len_--;
    }

    void truncate(size_t n) {
        if (n < len_) len_ = n;
    }

    // A zeroed array of n elements in place of whatever was held
    Status resizeZeroed(size_t n) {
        Status st = reserve(n);
        if (st != Status::Ok) return st;
        if (n) memset(static_cast<void*>(items_), 0, n * sizeof(T));
        len_ = n;
        return Status::Ok;
    }

    void freeAll() {
        free(items_);
        items_ = nullptr;
        len_ = 0;
        cap_ = 0;
    }

private:
    T* items_ = nullptr;
    size_t len_ = 0;
    size_t cap_ = 0;
};

}  // namespace geas::rt
