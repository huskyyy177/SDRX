#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace sdrx {

struct LogEntry {
    std::uint64_t epochMs = 0;
    int level = 2; // spdlog level value
    std::uint64_t threadId = 0;
    std::string message;
};

class Log {
public:
    static bool init(const std::filesystem::path& logDirectory, bool verbose = false);
    static void shutdown();

    static std::string logFilePath();
    static std::vector<LogEntry> recent(std::size_t count);
};

} // namespace sdrx
