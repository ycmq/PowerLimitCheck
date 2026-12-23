#pragma once

#include "../core/model.h"

#include <atomic>
#include <functional>
#include <optional>
#include <vector>

namespace plc::win {

SystemIdentity CollectSystemIdentity();
bool IsServiceRunning(const wchar_t* service_name);

WindowsPowerSnapshot CollectWindowsPowerSnapshot();
bool ReadProcessorMhzLimitStatus(
    std::optional<uint32_t>& max_mhz,
    std::optional<uint32_t>& min_limit,
    std::optional<uint32_t>& max_limit,
    bool& any_capped);

struct PdhSample {
    std::optional<double> processor_freq_mhz;
    std::optional<double> pct_processor_performance;
    std::optional<double> effective_mhz;
    std::optional<double> pct_performance_limit;
    std::optional<uint64_t> perf_limit_flags;
    std::optional<double> pct_processor_utility;
    std::optional<double> thermal_zone_min_passive_limit;
    std::optional<uint64_t> thermal_zone_throttle_reasons;
    std::optional<double> thermal_zone_max_temp_c;
};

class PdhSampler {
public:
    PdhSampler();
    ~PdhSampler();

    PdhSampler(const PdhSampler&) = delete;
    PdhSampler& operator=(const PdhSampler&) = delete;

    bool IsOk() const { return ok_; }
    bool CollectPrimingSample();
    PdhSample ReadSample();

private:
    struct Impl;
    Impl* impl_ = nullptr;
    bool ok_ = false;
};

EventLogSummary CollectEventLogSummary();
std::vector<NvmlGpuSnapshot> CollectNvmlGpus();
AsusProbeData CollectAsusProbeData(OemBrand brand);
LenovoProbeData CollectLenovoProbeData(OemBrand brand);

std::optional<double> ReadQuickOemCpuTempC(OemBrand brand);

LoadProbeResult RunControlledLoadProbe(
    OemBrand brand,
    double base_mhz,
    std::atomic<bool>* cancel_flag,
    std::function<void(int percent, const char* status)> progress_cb);

} // namespace plc::win
