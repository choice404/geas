// Owned is a pointer to plain heap the engine got from calloc or malloc and
// gives back with free, one owner at a time. Every struct the engine keeps on
// the heap is an implicit lifetime type whose all zero bytes are its empty
// state, so allocZeroed is the whole of its construction and the matching
// teardown is an explicit call before the free, never a destructor the
// language runs behind the reader's back
#pragma once

#include <cstdlib>
#include <utility>

namespace geas::rt {

// A zeroed T on the heap, nullptr when the allocation fails
template <class T>
T* allocZeroed() {
    return static_cast<T*>(calloc(1, sizeof(T)));
}

// A zeroed array of n T, nullptr when it cannot be had
template <class T>
T* allocZeroedArray(size_t n) {
    if (n == 0) return nullptr;
    return static_cast<T*>(calloc(n, sizeof(T)));
}

template <class T>
class Owned {
public:
    Owned() = default;
    explicit Owned(T* ptr) : ptr_(ptr) {}
    Owned(const Owned&) = delete;
    Owned& operator=(const Owned&) = delete;
    Owned(Owned&& other) : ptr_(std::exchange(other.ptr_, nullptr)) {}

    Owned& operator=(Owned&& other) {
        if (this != &other) {
            free(ptr_);
            ptr_ = std::exchange(other.ptr_, nullptr);
        }
        return *this;
    }

    ~Owned() { free(ptr_); }

    T* get() const { return ptr_; }
    T* operator->() const { return ptr_; }
    T& operator*() const { return *ptr_; }
    T& operator[](size_t i) const { return ptr_[i]; }
    explicit operator bool() const { return ptr_ != nullptr; }

    // Frees what is held and takes ptr in its place
    void reset(T* ptr) {
        free(ptr_);
        ptr_ = ptr;
    }

    // Hands the pointer to a new owner, this one left empty
    T* release() { return std::exchange(ptr_, nullptr); }

private:
    T* ptr_ = nullptr;
};

}  // namespace geas::rt
