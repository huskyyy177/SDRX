#include "log/Log.h"

#include <spdlog/async.h>
#include <spdlog/sinks/base_sink.h>
#include <spdlog/sinks/rotating_file_sink.h>
#if defined(_WIN32)
#include <spdlog/sinks/msvc_sink.h>
#endif
#include <spdlog/spdlog.h>

#include <deque>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <stdexcept>

namespace sdrx {
namespace {

struct MemoryState {
    std::mutex mutex;
    std::deque<LogEntry> entries;
};

MemoryState& memoryState() {
    static MemoryState state;
    return state;
}

std::string& logPathStorage() {
    static std::string path;
    return path;
}

class MemorySink final : public spdlog::sinks::base_sink<std::mutex> {
protected:
    void sink_it_(const spdlog::details::log_msg& msg) override {
        LogEntry entry;
        entry.epochMs = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(msg.time.time_since_epoch()).count());
        entry.level = static_cast<int>(msg.level);
        entry.threadId = static_cast<std::uint64_t>(msg.thread_id);
        entry.message = fmt::to_string(msg.payload);

        MemoryState& state = memoryState();
        std::lock_guard lock(state.mutex);
        state.entries.push_back(std::move(entry));
        while (state.entries.size() > 2000) {
            state.entries.pop_front();
        }
    }

    void flush_() override {}
};

} // namespace

bool Log::init(const std::filesystem::path& logDirectory, bool verbose) {
    try {
        std::filesystem::create_directories(logDirectory);
        const std::filesystem::path path = logDirectory / "sdrx.log";
        logPathStorage() = path.string();

        auto fileSink = std::make_shared<spdlog::sinks::rotating_file_sink_mt>(path.string(),
                                                                               5 * 1024 * 1024, 3);
        auto memorySink = std::make_shared<MemorySink>();
        std::vector<spdlog::sink_ptr> sinks{fileSink, memorySink};
#if defined(_WIN32)
        sinks.push_back(std::make_shared<spdlog::sinks::msvc_sink_mt>());
#endif

        spdlog::init_thread_pool(8192, 1);
        auto logger = std::make_shared<spdlog::async_logger>(
            "sdrx", sinks.begin(), sinks.end(), spdlog::thread_pool(),
            spdlog::async_overflow_policy::overrun_oldest);
        logger->set_level(verbose ? spdlog::level::debug : spdlog::level::info);
        logger->set_pattern("[%Y-%m-%d %H:%M:%S.%e] [%^%l%$] [t:%t] %v");
        logger->flush_on(spdlog::level::info);
        spdlog::register_logger(logger);
        spdlog::set_default_logger(logger);
        spdlog::flush_on(spdlog::level::warn);
        spdlog::flush_every(std::chrono::seconds(1));

        spdlog::info("SDRX logging started: {}", path.string());
        return true;
    } catch (const std::exception& exception) {
        fprintf(stderr, "SDRX log init failed: %s\n", exception.what());
        return false;
    }
}

void Log::shutdown() {
    spdlog::shutdown();
}

std::string Log::logFilePath() {
    return logPathStorage();
}

std::vector<LogEntry> Log::recent(std::size_t count) {
    MemoryState& state = memoryState();
    std::lock_guard lock(state.mutex);
    const std::size_t begin = state.entries.size() > count ? state.entries.size() - count : 0;
    return std::vector<LogEntry>(state.entries.begin() + static_cast<std::ptrdiff_t>(begin),
                                 state.entries.end());
}

} // namespace sdrx
