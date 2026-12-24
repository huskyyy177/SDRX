// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/Types.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

namespace sdrx {

// One acquisition thread writes directly into a page. A published range is
// immutable until every consumer has let go, including across queue resets.
// Subsequent short reads can use the unwritten suffix of the same page.
class IqBlockPool {
public:
    static constexpr std::size_t maxRead=4096;
    static constexpr std::size_t pageSize=4*maxRead;
private:
    struct Page {
        alignas(64) std::atomic<unsigned> users{0};
        alignas(64) std::array<cf32,pageSize> samples;
    };
public:
    class Block {
        friend class IqBlockPool;
        Page* page_=nullptr;
        std::span<const cf32> data_;
        Block(Page* p,std::span<const cf32> data) noexcept : page_(p),data_(data) {
            if (p) p->users.fetch_add(1,std::memory_order_relaxed);
        }
    public:
        Block()=default;
        Block(const Block& other) noexcept : Block(other.page_,other.data_) {}
        Block(Block&& other) noexcept : page_(std::exchange(other.page_,nullptr)),data_(std::exchange(other.data_,{})) {}
        Block& operator=(Block other) noexcept {
            std::swap(page_,other.page_);
            std::swap(data_,other.data_);
            return *this;
        }
        ~Block() {
            if (page_) page_->users.fetch_sub(1,std::memory_order_release);
        }
        std::span<const cf32> samples() const { return data_; }
        const void* page() const { return page_; }
    };

    explicit IqBlockPool(std::size_t pages) : count_(pages),pages_(std::make_unique<Page[]>(pages)) {}
    // A new request also abandons a timed-out or cancelled read.
    std::span<cf32> writable(std::size_t length) {
        if (!length || length>maxRead) throw std::invalid_argument("Invalid IQ read size");
        if (used_+length>pageSize) {
            std::size_t visited=0;
            do {
                if (++visited>count_) throw std::logic_error("IQ page budget exhausted");
                cursor_=(cursor_+1)%count_;
            } while (pages_[cursor_].users.load(std::memory_order_acquire));
            used_=0;
        }
        reserved_=length;
        return {pages_[cursor_].samples.data()+used_,length};
    }
    Block seal(std::size_t count) {
        if (!count || count>reserved_) throw std::logic_error("Invalid IQ publication");
        reserved_=0;
        auto& page=pages_[cursor_];
        used_+=count;
        return {&page,{page.samples.data()+used_-count,count}};
    }
private:
    std::size_t count_,cursor_=0,used_=pageSize,reserved_=0;
    std::unique_ptr<Page[]> pages_;
};

// Single producer, single consumer. Metadata travels with the exact samples
// that generated it. The sample budget is independent of transfer size.
// A separate page limit bounds fragmentation when a stalled reader retains
// isolated short blocks separated by long stretches of discarded data.
template<class Metadata>
class IqBlockQueue {
    struct Entry {
        IqBlockPool::Block block;
        Metadata tag{};
        bool first=false;
    };
public:
    IqBlockQueue(std::size_t capacity,std::size_t slots,std::size_t pageBudget)
        : capacity_(capacity),pageBudget_(pageBudget),entries_(slots) {}
    std::size_t capacity() const { return capacity_; }
    std::size_t readAvailable() const { return samples_.load(std::memory_order_relaxed); }
    std::size_t writeAvailable() const { return capacity_-readAvailable(); }
    bool push(const IqBlockPool::Block& block,const Metadata& tag) {
        const auto n=block.samples().size();
        const auto head=head_.load(std::memory_order_relaxed);
        const bool first=lastPage_!=block.page();
        if (!n || n>writeAvailable() || head-tail_.load(std::memory_order_acquire)>=entries_.size() ||
            (first && pages_.load(std::memory_order_relaxed)>=pageBudget_)) return false;
        auto& dst=entries_[head%entries_.size()];
        dst={block,tag,first};
        lastPage_=block.page();
        if (first) pages_.fetch_add(1,std::memory_order_relaxed);
        samples_.fetch_add(n,std::memory_order_relaxed);
        head_.store(head+1,std::memory_order_release);
        return true;
    }
    IqBlockPool::Block pop(Metadata& tag) {
        const auto tail=tail_.load(std::memory_order_relaxed);
        if (tail==head_.load(std::memory_order_acquire)) return {};
        auto& entry=entries_[tail%entries_.size()];
        auto block=std::move(entry.block);
        tag=entry.tag;
        if (entry.first) pages_.fetch_sub(1,std::memory_order_relaxed);
        samples_.fetch_sub(block.samples().size(),std::memory_order_relaxed);
        tail_.store(tail+1,std::memory_order_release);
        return block;
    }
    // Both parties stopped or externally serialized. An already popped
    // range remains pinned even if its entire queue is flushed here.
    void reset() {
        const auto end=head_.load(std::memory_order_relaxed);
        for (auto i=tail_.load(std::memory_order_relaxed);i<end;++i)
            entries_[i%entries_.size()].block={};
        lastPage_=nullptr;
        samples_=0;pages_=0;
        tail_=0;head_=0;
    }
private:
    const std::size_t capacity_,pageBudget_;
    std::vector<Entry> entries_;
    const void* lastPage_=nullptr;
    alignas(64) std::atomic<std::uint64_t> head_{0};
    alignas(64) std::atomic<std::uint64_t> tail_{0};
    alignas(64) std::atomic<std::size_t> samples_{0},pages_{0};
};

} // namespace sdrx
