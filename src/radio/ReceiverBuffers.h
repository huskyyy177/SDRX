#pragma once
#include <QFile>
#include <QThreadPool>
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <semaphore>
#include <span>
#include <thread>

namespace sdrx::radio {
// Cancel the worker first, then reap it off the DSP thread. At saturation
// apply backpressure instead of leaking child processes or their input buffers.
class ReceiverCleanup {
public:
    static ReceiverCleanup& shared() { static ReceiverCleanup instance; return instance; }
    template<class T> void retire(std::unique_ptr<T>& owner) {
        if (!owner) return;
        if (!slots_.try_acquire()) { owner.reset(); return; }
        pool_.start([this, instance=std::move(owner)]() mutable {
            instance.reset();
            slots_.release();
        });
    }
    void drain() { pool_.waitForDone(); }
private:
    ReceiverCleanup() { pool_.setMaxThreadCount(2); }
    std::counting_semaphore<32> slots_{32};
    QThreadPool pool_;
};

// All queues contain 48 kHz output frames. Retain the latest complete frames.
inline constexpr std::size_t voiceFramesLimit=48000/4;
template<class Buffer>
std::uint64_t appendSpeech(Buffer& buffer, std::span<const float> samples, std::size_t channels=1) {
    const auto capacity=voiceFramesLimit*channels;
    const auto total=buffer.size()+samples.size();
    const auto drop=total>capacity ? total-capacity : 0;
    if (drop) {
        const auto stale=std::min(drop,buffer.size());
        buffer.erase(buffer.begin(),buffer.begin()+stale);
        samples=samples.subspan(drop-stale);
    }
    buffer.insert(buffer.end(),samples.begin(),samples.end());
    return drop/channels;
}

// Disk operations, including create/flush, take place exclusively on this thread.
// Overflow seals the sink and writes the already accepted prefix in order.
class OrderedFileWriter {
public:
    explicit OrderedFileWriter(const std::filesystem::path& path, std::size_t capacity=8*1024*1024,
                               std::chrono::milliseconds delay={})
        : path_(path),capacity_(capacity),delay_(delay),worker_([this]{run();}) {}
    ~OrderedFileWriter() { finish(); }
    void finish() {
        {std::lock_guard lock(mutex_); closing_=true;}
        ready_.notify_one();
        if (worker_.joinable()) worker_.join();
    }
    bool append(QByteArray data) {
        if (data.isEmpty()) return true;
        std::lock_guard lock(mutex_);
        if (closing_) return false;
        if (std::size_t(data.size())>capacity_-pending_ || queue_.size()>=4096) {
            error_="记录队列已满，已停止写入";
            closing_=true;
            ready_.notify_one();
            return false;
        }
        pending_+=data.size();
        peak_=std::max(peak_,pending_);
        queue_.push_back(std::move(data));
        ready_.notify_one();
        return true;
    }
    std::size_t peak() const {std::lock_guard lock(mutex_);return peak_;}
    std::string error() const {std::lock_guard lock(mutex_);return error_;}
    std::string name() const {return QString::fromStdU16String(path_.u16string()).toStdString();}
private:
    void fail(QFile& file) {
        std::lock_guard lock(mutex_);
        closing_=true;
        error_=file.errorString().toStdString();
        queue_.clear();pending_=0;
    }
    void run() {
        QFile file(path_);
        if (!file.open(QIODevice::WriteOnly|QIODevice::NewOnly)) {fail(file);return;}
        qint64 committed=0;
        for (;;) {
            QByteArray data;
            {
                std::unique_lock lock(mutex_);
                ready_.wait(lock,[this]{return closing_ || !queue_.empty();});
                if (queue_.empty()) break;
                data=std::move(queue_.front());queue_.pop_front();
            }
            if (delay_.count()>0) std::this_thread::sleep_for(delay_);
            if (file.write(data)!=data.size() || !file.flush()) {
                fail(file);file.resize(committed);break;
            }
            committed+=data.size();
            std::lock_guard lock(mutex_);
            pending_-=data.size();
        }
        if (!committed) file.remove();
    }
    const std::filesystem::path path_;
    const std::size_t capacity_;
    const std::chrono::milliseconds delay_;
    mutable std::mutex mutex_;
    std::condition_variable ready_;
    std::deque<QByteArray> queue_;
    std::size_t pending_=0,peak_=0;
    std::string error_;
    bool closing_=false;
    std::jthread worker_;
};
} // namespace sdrx::radio
