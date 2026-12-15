#include "heap.hpp"

#include <cstdint>
#include <cstdlib>

namespace geas::rt {

uint8_t* Heap::take(uint64_t n) {
    if (n > SIZE_MAX - sizeof(HeapBlock)) return nullptr;
    auto* block = static_cast<HeapBlock*>(malloc(sizeof(HeapBlock) + static_cast<size_t>(n)));
    if (!block) return nullptr;
    block->next = head_;
    head_ = block;
    return reinterpret_cast<uint8_t*>(block + 1);
}

void Heap::release(HeapBlock* mark) {
    while (head_ && head_ != mark) {
        HeapBlock* block = head_;
        head_ = block->next;
        free(block);
    }
}

}  // namespace geas::rt
