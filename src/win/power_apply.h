#pragma once

#include "../core/model.h"

#include <string>
#include <vector>

namespace plc::win {

struct ApplyActionResult {
    std::string layer;
    bool attempted = false;
    bool succeeded = false;
    bool access_denied = false;
    std::string detail;
};

struct ApplyPerformanceReport {
    bool any_succeeded = false;
    bool any_access_denied = false;
    std::vector<ApplyActionResult> actions;

    std::string FormatSummary() const;
};

// Opt-in action: applies Windows Best Performance overlay + Balanced base plan +
// unconstrained CPU AC policy, and (when supported) Lenovo/ASUS OEM Performance/Turbo mode.
ApplyPerformanceReport ApplyMaxPerformanceMode(const SystemIdentity& identity);

} // namespace plc::win
