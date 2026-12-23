#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace sdrx {

// Wait-free single-producer / single-consumer ring buffer.
// Positions are monotonic 64-bit counters; the capacity is rounded up to a power of two.
template <typename T>
class SpscRingBuffer {
public:
    explicit SpscRingBuffer(std::size_t capacity) {
        if (capacity == 0) {
            throw std::invalid_argument("SpscRingBuffer capacity must be > 0");
        }
        std::size_t cap = 1;
        while (cap < capacity) {
            cap <<= 1;
        }
        capacity_ = cap;
        mask_ = cap - 1;
        buffer_.resize(cap);
    }

    SpscRingBuffer(const SpscRingBuffer&) = delete;
    SpscRingBuffer& operator=(const SpscRingBuffer&) = delete;

    std::size_t capacity() const { return capacity_; }

    std::size_t readAvailable() const {
        const std::uint64_t tail = tail_.load(std::memory_order_relaxed);
        const std::uint64_t head = head_.load(std::memory_order_acquire);
        // A monitoring thread can observe positions from slightly different
        // instants. Never expose an underflow or more than the ring capacity.
        return std::min(capacity_, static_cast<std::size_t>(head - tail));
    }

    std::size_t writeAvailable() const { return capacity_ - readAvailable(); }

    // Only safe while both producer and consumer are stopped.
    void reset() {
        head_.store(0, std::memory_order_relaxed);
        tail_.store(0, std::memory_order_relaxed);
    }

    std::size_t write(const T* src, std::size_t count) {
        const std::uint64_t head = head_.load(std::memory_order_relaxed);
        const std::uint64_t tail = tail_.load(std::memory_order_acquire);
        const std::size_t free = capacity_ - static_cast<std::size_t>(head - tail);
        const std::size_t n = std::min(count, free);
        if (n == 0) {
            return 0;
        }
        const std::size_t pos = static_cast<std::size_t>(head) & mask_;
        const std::size_t first = std::min(n, capacity_ - pos);
        std::memcpy(buffer_.data() + pos, src, first * sizeof(T));
        if (n > first) {
            std::memcpy(buffer_.data(), src + first, (n - first) * sizeof(T));
        }
        head_.store(head + n, std::memory_order_release);
        return n;
    }

    std::uint64_t consumed() const { return tail_.load(std::memory_order_acquire); }
    std::uint64_t published() const { return head_.load(std::memory_order_acquire); }
    std::size_t discardThrough(std::uint64_t limit) {
        const auto tail=tail_.load(std::memory_order_relaxed);
        return limit>tail ? discard(static_cast<std::size_t>(limit-tail)) : 0;
    }
    // Like read(), only the consumer may advance the tail.
    std::size_t discard(std::size_t count) {
        const auto tail = tail_.load(std::memory_order_relaxed);
        const auto n = std::min(count, static_cast<std::size_t>(head_.load(std::memory_order_acquire) - tail));
        tail_.store(tail + n, std::memory_order_release);
        return n;
    }

    // A consumer-only snapshot, valid until the consumer next advances tail.
    // The producer cannot overwrite these elements before discard/read.
    struct ReadWindow {
        const T* data;
        std::size_t start,mask,count;
        const T& operator[](std::size_t i) const { return data[(start+i)&mask]; }
    };
    ReadWindow readWindow() const {
        const auto tail=tail_.load(std::memory_order_relaxed);
        return {buffer_.data(),std::size_t(tail)&mask_,mask_,
                std::size_t(head_.load(std::memory_order_acquire)-tail)};
    }
    std::size_t read(T* dst, std::size_t count) {
        const std::uint64_t tail = tail_.load(std::memory_order_relaxed);
        const std::uint64_t head = head_.load(std::memory_order_acquire);
        const std::size_t available = static_cast<std::size_t>(head - tail);
        const std::size_t n = std::min(count, available);
        if (n == 0) {
            return 0;
        }
        const std::size_t pos = static_cast<std::size_t>(tail) & mask_;
        const std::size_t first = std::min(n, capacity_ - pos);
        std::memcpy(dst, buffer_.data() + pos, first * sizeof(T));
        if (n > first) {
            std::memcpy(dst + first, buffer_.data(), (n - first) * sizeof(T));
        }
        tail_.store(tail + n, std::memory_order_release);
        return n;
    }

private:
    std::vector<T> buffer_;
    std::size_t capacity_ = 0;
    std::size_t mask_ = 0;
    alignas(64) std::atomic<std::uint64_t> head_{0};
    alignas(64) std::atomic<std::uint64_t> tail_{0};
};

} // namespace sdrx
