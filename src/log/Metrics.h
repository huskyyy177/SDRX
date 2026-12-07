#pragma once

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace sdrx {

class Metrics {
public:
    static Metrics& instance();

    void set(const std::string& name, double value);
    void add(const std::string& name, double value);
    double get(const std::string& name);
    std::vector<std::pair<std::string, double>> snapshot() const;

private:
    Metrics() = default;
};

inline void metricSet(const std::string& name, double value) {
    Metrics::instance().set(name, value);
}

inline void metricAdd(const std::string& name, double value) {
    Metrics::instance().add(name, value);
}

inline double metricGet(const std::string& name) {
    return Metrics::instance().get(name);
}

} // namespace sdrx
