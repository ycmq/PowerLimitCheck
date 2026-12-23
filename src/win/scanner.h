#pragma once

#include "../core/model.h"

#include <atomic>
#include <functional>

namespace plc::win {

DiagnosticReport RunFullScan(
    std::function<void(const char* status)> status_cb = nullptr);

DiagnosticReport RunLoadProbeAndReanalyze(
    DiagnosticReport existing_report,
    std::atomic<bool>* cancel_flag = nullptr,
    std::function<void(int percent, const char* status)> progress_cb = nullptr);

} // namespace plc::win
