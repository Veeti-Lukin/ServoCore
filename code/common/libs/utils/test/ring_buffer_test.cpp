#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

#include "utils/RingBuffer.h"

namespace {

// Holds one item less than its size.
constexpr size_t K_SIZE     = 4;
constexpr size_t K_CAPACITY = K_SIZE - 1;

std::vector<int> popAll(utils::RingBuffer<K_SIZE>& ring) {
    std::vector<int> items;
    while (!ring.isEmpty()) items.push_back(ring.pop());
    return items;
}

}  // namespace

TEST(RingBuffer, itemsComeOutInTheOrderTheyWentIn) {
    utils::RingBuffer<K_SIZE> ring;
    for (int round = 0; round < 5; round++) {  // enough to wrap around
        EXPECT_TRUE(ring.push(1));
        EXPECT_TRUE(ring.push(2));
        EXPECT_EQ(ring.bytesAvailable(), 2u);
        EXPECT_EQ(ring.freeSpace(), K_CAPACITY - 2);
        EXPECT_EQ(popAll(ring), (std::vector<int>{1, 2}));
    }
}

TEST(RingBuffer, peekShowsTheOldestItemWithoutRemovingIt) {
    utils::RingBuffer<K_SIZE> ring;
    ring.push(1);
    ring.push(2);
    EXPECT_EQ(ring.peek(), 1);
    EXPECT_EQ(popAll(ring), (std::vector<int>{1, 2}));
}

TEST(RingBuffer, readingAnEmptyBufferGivesZeroAndLeavesItUsable) {
    utils::RingBuffer<K_SIZE> ring;
    EXPECT_EQ(ring.peek(), 0);
    EXPECT_EQ(ring.pop(), 0);
    EXPECT_TRUE(ring.isEmpty());

    ring.push(1);
    EXPECT_EQ(popAll(ring), (std::vector<int>{1}));
}

TEST(RingBuffer, rejectsNewItemsWhenFullByDefault) {
    utils::RingBuffer<K_SIZE> ring;
    for (uint8_t item = 1; item <= K_CAPACITY; item++) EXPECT_TRUE(ring.push(item));
    EXPECT_TRUE(ring.isFull());

    EXPECT_FALSE(ring.push(99));
    EXPECT_EQ(popAll(ring), (std::vector<int>{1, 2, 3}));
}

TEST(RingBuffer, overwritesTheOldestItemsWhenFullIfAskedTo) {
    utils::RingBuffer<K_SIZE> ring(utils::WhenFull::overwrite_oldest);
    for (uint8_t item = 1; item <= 10; item++) {
        EXPECT_TRUE(ring.push(item));
    }
    EXPECT_TRUE(ring.isFull());
    EXPECT_EQ(ring.bytesAvailable(), K_CAPACITY);
    EXPECT_EQ(popAll(ring), (std::vector<int>{8, 9, 10}));
}
