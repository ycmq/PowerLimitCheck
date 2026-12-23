#include "probes.h"
#include "win_common.h"

#include <pdh.h>
#include <pdhmsg.h>

#include <vector>

namespace plc::win {

namespace {

std::optional<double> ReadSingleDouble(PDH_HCOUNTER counter) {
    if (!counter) return std::nullopt;
    PDH_FMT_COUNTERVALUE val{};
    if (PdhGetFormattedCounterValue(counter, PDH_FMT_DOUBLE, nullptr, &val) != ERROR_SUCCESS) {
        return std::nullopt;
    }
    if (val.CStatus != PDH_CSTATUS_VALID_DATA && val.CStatus != PDH_CSTATUS_NEW_DATA) {
        return std::nullopt;
    }
    return val.doubleValue;
}

std::optional<uint64_t> ReadSingleU64(PDH_HCOUNTER counter) {
    if (!counter) return std::nullopt;
    PDH_FMT_COUNTERVALUE val{};
    if (PdhGetFormattedCounterValue(counter, PDH_FMT_LARGE, nullptr, &val) != ERROR_SUCCESS) {
        return std::nullopt;
    }
    if (val.CStatus != PDH_CSTATUS_VALID_DATA && val.CStatus != PDH_CSTATUS_NEW_DATA) {
        return std::nullopt;
    }
    return static_cast<uint64_t>(val.largeValue);
}

std::vector<double> ReadArrayDouble(PDH_HCOUNTER counter) {
    std::vector<double> out;
    if (!counter) return out;
    DWORD buf_size = 0;
    DWORD item_count = 0;
    PDH_STATUS st = PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE, &buf_size, &item_count, nullptr);
    if (st != static_cast<PDH_STATUS>(PDH_MORE_DATA) || buf_size == 0) {
        return out;
    }
    std::vector<BYTE> buf(buf_size);
    auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buf.data());
    st = PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE, &buf_size, &item_count, items);
    if (st != ERROR_SUCCESS) return out;
    for (DWORD i = 0; i < item_count; ++i) {
        if (items[i].FmtValue.CStatus == PDH_CSTATUS_VALID_DATA ||
            items[i].FmtValue.CStatus == PDH_CSTATUS_NEW_DATA) {
            out.push_back(items[i].FmtValue.doubleValue);
        }
    }
    return out;
}

std::vector<uint64_t> ReadArrayU64(PDH_HCOUNTER counter) {
    std::vector<uint64_t> out;
    if (!counter) return out;
    DWORD buf_size = 0;
    DWORD item_count = 0;
    PDH_STATUS st = PdhGetFormattedCounterArrayW(counter, PDH_FMT_LARGE, &buf_size, &item_count, nullptr);
    if (st != static_cast<PDH_STATUS>(PDH_MORE_DATA) || buf_size == 0) {
        return out;
    }
    std::vector<BYTE> buf(buf_size);
    auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buf.data());
    st = PdhGetFormattedCounterArrayW(counter, PDH_FMT_LARGE, &buf_size, &item_count, items);
    if (st != ERROR_SUCCESS) return out;
    for (DWORD i = 0; i < item_count; ++i) {
        if (items[i].FmtValue.CStatus == PDH_CSTATUS_VALID_DATA ||
            items[i].FmtValue.CStatus == PDH_CSTATUS_NEW_DATA) {
            out.push_back(static_cast<uint64_t>(items[i].FmtValue.largeValue));
        }
    }
    return out;
}

} // namespace

struct PdhSampler::Impl {
    PDH_HQUERY query = nullptr;
    PDH_HCOUNTER freq = nullptr;
    PDH_HCOUNTER pct_perf = nullptr;
    PDH_HCOUNTER pct_limit = nullptr;
    PDH_HCOUNTER limit_flags = nullptr;
    PDH_HCOUNTER pct_util = nullptr;
    PDH_HCOUNTER tz_passive = nullptr;
    PDH_HCOUNTER tz_reasons = nullptr;
    PDH_HCOUNTER tz_temp = nullptr;
};

PdhSampler::PdhSampler() : impl_(new Impl()) {
    if (PdhOpenQueryW(nullptr, 0, &impl_->query) != ERROR_SUCCESS) {
        return;
    }

    // Use PdhAddEnglishCounterW so counter paths work regardless of Windows UI language.
    PdhAddEnglishCounterW(impl_->query, L"\\Processor Information(_Total)\\Processor Frequency", 0, &impl_->freq);
    PdhAddEnglishCounterW(impl_->query, L"\\Processor Information(_Total)\\% Processor Performance", 0, &impl_->pct_perf);
    PdhAddEnglishCounterW(impl_->query, L"\\Processor Information(_Total)\\% Performance Limit", 0, &impl_->pct_limit);
    PdhAddEnglishCounterW(impl_->query, L"\\Processor Information(_Total)\\Performance Limit Flags", 0, &impl_->limit_flags);
    PdhAddEnglishCounterW(impl_->query, L"\\Processor Information(_Total)\\% Processor Utility", 0, &impl_->pct_util);
    PdhAddEnglishCounterW(impl_->query, L"\\Thermal Zone Information(*)\\% Passive Limit", 0, &impl_->tz_passive);
    PdhAddEnglishCounterW(impl_->query, L"\\Thermal Zone Information(*)\\Throttle Reasons", 0, &impl_->tz_reasons);
    PdhAddEnglishCounterW(impl_->query, L"\\Thermal Zone Information(*)\\Temperature", 0, &impl_->tz_temp);

    ok_ = (impl_->freq || impl_->pct_perf || impl_->pct_limit || impl_->limit_flags);
}

PdhSampler::~PdhSampler() {
    if (impl_) {
        if (impl_->query) {
            PdhCloseQuery(impl_->query);
        }
        delete impl_;
        impl_ = nullptr;
    }
}

bool PdhSampler::CollectPrimingSample() {
    if (!ok_ || !impl_ || !impl_->query) return false;
    return PdhCollectQueryData(impl_->query) == ERROR_SUCCESS;
}

PdhSample PdhSampler::ReadSample() {
    PdhSample s;
    if (!ok_ || !impl_ || !impl_->query) return s;

    if (PdhCollectQueryData(impl_->query) != ERROR_SUCCESS) {
        return s;
    }

    s.processor_freq_mhz = ReadSingleDouble(impl_->freq);
    s.pct_processor_performance = ReadSingleDouble(impl_->pct_perf);
    s.pct_performance_limit = ReadSingleDouble(impl_->pct_limit);
    s.perf_limit_flags = ReadSingleU64(impl_->limit_flags);
    s.pct_processor_utility = ReadSingleDouble(impl_->pct_util);

    if (s.processor_freq_mhz.has_value() && s.pct_processor_performance.has_value() &&
        *s.processor_freq_mhz > 0.0 && *s.pct_processor_performance > 0.0) {
        s.effective_mhz = (*s.processor_freq_mhz) * (*s.pct_processor_performance) / 100.0;
    }

    auto passives = ReadArrayDouble(impl_->tz_passive);
    for (double p : passives) {
        if (p >= 0.0 && p <= 100.0) {
            if (!s.thermal_zone_min_passive_limit.has_value() || p < *s.thermal_zone_min_passive_limit) {
                s.thermal_zone_min_passive_limit = p;
            }
        }
    }

    auto reasons = ReadArrayU64(impl_->tz_reasons);
    uint64_t combined = 0;
    for (uint64_t r : reasons) combined |= r;
    if (!reasons.empty()) s.thermal_zone_throttle_reasons = combined;

    auto temps_k = ReadArrayDouble(impl_->tz_temp);
    for (double tk : temps_k) {
        // Reject uninitialized/bogus ACPI thermal zone values (0 K, > 420 K).
        if (tk > 273.15 && tk <= 420.0) {
            double tc = tk - 273.15;
            if (!s.thermal_zone_max_temp_c.has_value() || tc > *s.thermal_zone_max_temp_c) {
                s.thermal_zone_max_temp_c = tc;
            }
        }
    }

    return s;
}

} // namespace plc::win
