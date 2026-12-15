// The heap of one instance: a singly linked chain of malloc'd blocks, each
// header riding in front of the caller's bytes, so an explicit break frees
// everything a fulfillment built in one walk. The layout and the rules are the
// C runtime's: a block is never freed alone, a mark names everything linked in
// so far, and a release frees every block in front of it. Heap takes no lock
// of its own; the instance lock guards it, see contract.hpp
#pragma once

#include <cstdint>

namespace geas::rt {

struct HeapBlock {
    HeapBlock* next;
};

class Heap {
public:
    // n fresh bytes linked onto the chain, nullptr when n is past what a
    // block can hold or malloc refuses
    uint8_t* take(uint64_t n);

    // The block at the head, standing for everything linked in so far
    HeapBlock* mark() const { return head_; }

    // Frees every block linked in after mark
    void release(HeapBlock* mark);

    // Frees the whole chain
    void freeAll() { release(nullptr); }

    bool isEmpty() const { return head_ == nullptr; }

private:
    HeapBlock* head_ = nullptr;
};

}  // namespace geas::rt
