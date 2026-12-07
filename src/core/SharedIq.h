#pragma once
#include <cstddef>
#include <memory>
#include <string>

namespace sdrx {
// Single writer. The mapping stays open across source restarts in one RX window.
class SharedIq {
public:
    static std::shared_ptr<SharedIq> create(const std::string& key, std::string& error);
    ~SharedIq();
    void restart();
    void publish(const void* iq, std::size_t frames, double rate, double center);
private:
    struct State;
    explicit SharedIq(std::unique_ptr<State> state);
    std::unique_ptr<State> state_;
};
}
