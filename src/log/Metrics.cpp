#include "log/Metrics.h"

#include <algorithm>
#include <mutex>
#include <unordered_map>

namespace sdrx {
namespace {

struct State {
    mutable std::mutex mutex;
    std::unordered_map<std::string, double> values;
};

State& stateInstance() {
    static State state;
    return state;
}

} // namespace

Metrics& Metrics::instance() {
    static Metrics metrics;
    return metrics;
}

void Metrics::set(const std::string& name, double value) {
    State& state = stateInstance();
    std::lock_guard lock(state.mutex);
    state.values[name] = value;
}

void Metrics::add(const std::string& name, double value) {
    State& state = stateInstance();
    std::lock_guard lock(state.mutex);
    state.values[name] += value;
}

double Metrics::get(const std::string& name) {
    State& state = stateInstance();
    std::lock_guard lock(state.mutex);
    const auto it = state.values.find(name);
    return it == state.values.end() ? 0.0 : it->second;
}

std::vector<std::pair<std::string, double>> Metrics::snapshot() const {
    State& state = stateInstance();
    std::lock_guard lock(state.mutex);
    std::vector<std::pair<std::string, double>> result;
    result.reserve(state.values.size());
    for (const auto& [name, value] : state.values) {
        result.emplace_back(name, value);
    }
    std::sort(result.begin(), result.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });
    return result;
}

} // namespace sdrx
