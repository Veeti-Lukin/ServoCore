#ifndef RINGBUFFER_H
#define RINGBUFFER_H

#include <cstddef>
#include <cstdint>

namespace utils {

/// What RingBuffer::push() does when the buffer is full.
enum class WhenFull : uint8_t {
    reject_new,        ///< the new item is not stored
    overwrite_oldest,  ///< the oldest item is removed to make room, so the newest ones are kept
};

/**
 * @brief Ring/Circular buffer works with a FIFO (First in First Out) principle
 *
 *        NOT INTERRUPT SAFE! if used from interrupts and "main thread" user is
 *        responsible for handling the interrupt safety
 *
 * @tparam size number of slots in the ring buffer. One slot always stays free, so it holds size - 1 elements.
 */
template <size_t size>
class RingBuffer {
public:
    constexpr explicit RingBuffer(WhenFull when_full = WhenFull::reject_new) : when_full_(when_full) {}
    ~RingBuffer() = default;

    /**
     * @brief Adds a new item into the ring buffer
     * @param item the item to put into the buffer.
     * @return true if the item was stored, false otherwise. Always true with WhenFull::overwrite_oldest.
     */
    bool push(uint8_t item) volatile;

    /**
     * @brief Gets and removes the oldest element from the ring buffer
     * @return the oldest element, or 0 if the ring buffer is empty
     */
    uint8_t pop() volatile;

    /**
     * @brief Only gets the oldest element from the ring buffer
     *        does not remove it from the buffer
     * @return the oldest element, or 0 if the ring buffer is empty
     */
    [[nodiscard]] uint8_t peek() volatile const;

    /**
     * @brief Removes all elements from the ring buffer
     */
    void clear() volatile { tail_ = head_; }

    /**
     * @brief Checks if the ring buffer is full
     * @return true if full, false otherwise
     */
    [[nodiscard]] bool isFull() volatile const;

    /**
     * @brief Checks if the ring buffer is empty
     * @return true if empty, false otherwise
     */
    [[nodiscard]] bool isEmpty() volatile const;

    /**
     * @brief Tells the number of elements available for reading in the buffer
     * @return the number of elements available for reading
     */
    [[nodiscard]] size_t bytesAvailable() const volatile;

    /**
     * @brief Tells how many more elements fit in the buffer
     * @return the number of elements that can be added before the buffer is full
     */
    [[nodiscard]] size_t freeSpace() const volatile { return (size - 1) - bytesAvailable(); }

private:
    /// The index after this one, wrapping around at the end
    static constexpr size_t next(size_t index) { return index + 1 == size ? 0 : index + 1; }

    uint8_t buffer_[size] = {0};
    size_t  head_         = 0;
    size_t  tail_         = 0;

    WhenFull when_full_;
};

/// ------------------------ DEFINITIONS --------------------------------------

template <size_t size>
bool RingBuffer<size>::isEmpty() const volatile {
    return tail_ == head_;
}

template <size_t size>
bool RingBuffer<size>::isFull() const volatile {
    return next(head_) == tail_;
}

template <size_t size>
uint8_t RingBuffer<size>::peek() const volatile {
    if (isEmpty()) return 0;

    return buffer_[tail_];
}

template <size_t size>
uint8_t RingBuffer<size>::pop() volatile {
    if (isEmpty()) return 0;

    const uint8_t element = buffer_[tail_];
    tail_                 = next(tail_);
    return element;
}

template <size_t size>
bool RingBuffer<size>::push(uint8_t item) volatile {
    if (isFull()) {
        if (when_full_ == WhenFull::reject_new) return false;
        pop();
    }

    buffer_[head_] = item;
    head_          = next(head_);
    return true;
}

template <size_t size>
size_t RingBuffer<size>::bytesAvailable() const volatile {
    if (head_ >= tail_) {
        return head_ - tail_;
    }

    return size - tail_ + head_;
}

}  // namespace utils

#endif  // RINGBUFFER_H
