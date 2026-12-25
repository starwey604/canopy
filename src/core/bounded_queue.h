#pragma once
#include <cstddef>
#include <memory>
namespace canopy {
// Single-owner FIFO (callers provide synchronization). Storage is allocated
// once, off the reader's stack. A full queue never overwrites unread data.
template <class T, size_t N> class BoundedQueue {
    std::unique_ptr<T[]> entries_ = std::make_unique<T[]>(N);
    size_t first_{}, size_{};

public:
    bool empty() const { return !size_; }
    bool full() const { return size_ == N; }
    void clear() { first_ = size_ = 0; }
    // Caller checks full()/empty() before writing/reading.
    T& append() { return entries_[(first_ + size_++) % N]; }
    T& front() { return entries_[first_]; }
    void pop_front() {
        first_ = (first_ + 1) % N;
        --size_;
    }
};
} // namespace canopy
