#pragma once

#include <map>
#include <string>

namespace sdrx {

struct SoapyFrontendSettings {
    unsigned channel = 0;
    int referenceChannel = -1;
    std::string clockSource, timeSource;
    bool trackingFilter = false, hdr = false;
    std::string antenna; // Empty leaves the antenna selection to the driver.
    double bandwidthHz = -1.0; // Negative leaves the hardware filter at its default.
    std::map<std::string, double> gainStages; // Empty uses the overall gain control.
};

} // namespace sdrx
