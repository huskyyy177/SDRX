#include "core/SpscRingBuffer.h"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <thread>

using namespace sdrx;

TEST_CASE("Ring buffer wraps and preserves order", "[ring]") {
    SpscRingBuffer<int> ring(8);
    REQUIRE(ring.capacity() == 8);

    const int first[] = {1, 2, 3, 4, 5};
    REQUIRE(ring.write(first, 5) == 5);
    REQUIRE(ring.readAvailable() == 5);

    int out[4] = {};
    REQUIRE(ring.read(out, 4) == 4);
    REQUIRE(out[0] == 1);
    REQUIRE(out[3] == 4);

    const int next[] = {6, 7, 8, 9, 10, 11};
    REQUIRE(ring.write(next, 6) == 6);
    REQUIRE(ring.readAvailable() == 7);
    REQUIRE(ring.writeAvailable() == 1);

    int all[8] = {};
    REQUIRE(ring.read(all, 8) == 7);
    REQUIRE(all[0] == 5);
    REQUIRE(all[1] == 6);
    REQUIRE(all[6] == 11);
    REQUIRE(ring.readAvailable() == 0);
}

TEST_CASE("Single producer / single consumer stress", "[ring][thread]") {
    constexpr int total = 200000;
    SpscRingBuffer<int> ring(64);
    std::atomic<bool> failed{false};

    std::thread producer([&] {
        int value = 0;
        while (value < total) {
            if (ring.write(&value, 1) == 1) {
                ++value;
            } else {
                std::this_thread::yield();
            }
        }
    });

    std::thread consumer([&] {
        int expected = 0;
        while (expected < total) {
            int value = 0;
            if (ring.read(&value, 1) == 1) {
                if (value != expected) {
                    failed.store(true, std::memory_order_relaxed);
                }
                ++expected;
            } else {
                std::this_thread::yield();
            }
        }
    });

    producer.join();
    consumer.join();
    REQUIRE_FALSE(failed.load(std::memory_order_relaxed));
}
