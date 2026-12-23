#include "probes.h"
#include "win_common.h"
#include "../core/analyzer.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <thread>
#include <vector>

namespace plc::win {

namespace {

volatile double g_sink = 0.0;

void CpuBurnWorker(std::atomic<bool>* stop_flag) {
    double a = 1.000123;
    double b = 1.000456;
    uint64_t x = 0x9E3779B97F4A7C15ULL;
    while (!stop_flag->load(std::memory_order_relaxed)) {
        for (int i = 0; i < 4096; ++i) {
            a = a * 1.0000001 + b * 0.0000003;
            b = b * 0.9999999 + 0.0000002;
            x ^= x << 13;
            x ^= x >> 7;
            x ^= x << 17;
        }
        if (a > 1e6) a = 1.000123;
        if (b < 1e-6) b = 1.000456;
    }
    g_sink = a + b + static_cast<double>(x & 0xFF);
}

} // namespace

LoadProbeResult RunControlledLoadProbe(
    OemBrand brand,
    double base_mhz,
    std::atomic<bool>* cancel_flag,
    std::function<void(int percent, const char* status)> progress_cb) {
    constexpr double kDurationSec = 6.0;
    constexpr int kIntervalMs = 250;

    DWORD num_threads = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    if (num_threads == 0) {
        SYSTEM_INFO si{};
        GetSystemInfo(&si);
        num_threads = si.dwNumberOfProcessors;
    }
    if (num_threads == 0) num_threads = 1;
    if (num_threads > 64) num_threads = 64;

    PdhSampler pdh;
    if (pdh.IsOk()) {
        pdh.CollectPrimingSample();
    }

    std::atomic<bool> stop_workers{false};
    std::vector<std::thread> workers;
    workers.reserve(num_threads);
    for (DWORD i = 0; i < num_threads; ++i) {
        workers.emplace_back(CpuBurnWorker, &stop_workers);
    }

    auto start = std::chrono::steady_clock::now();
    std::vector<LoadSample> samples;
    samples.reserve(32);

    while (true) {
        Sleep(kIntervalMs);
        double elapsed = std::chrono::duration<double>(
                             std::chrono::steady_clock::now() - start)
                             .count();

        LoadSample s;
        s.elapsed_sec = elapsed;

        if (pdh.IsOk()) {
            auto ps = pdh.ReadSample();
            s.effective_mhz = ps.effective_mhz;
            s.pct_performance_limit = ps.pct_performance_limit;
            s.perf_limit_flags = ps.perf_limit_flags;
            s.passive_thermal_limit_pct = ps.thermal_zone_min_passive_limit;
            s.temp_c = ps.thermal_zone_max_temp_c;
        }

        std::optional<uint32_t> max_mhz, min_lim, max_lim;
        bool capped = false;
        if (ReadProcessorMhzLimitStatus(max_mhz, min_lim, max_lim, capped)) {
            s.mhz_limit_capped = capped;
            if (base_mhz <= 0.0 && max_mhz.has_value()) {
                base_mhz = static_cast<double>(*max_mhz);
            }
        }

        // Sample OEM CPU temp if ACPI thermal zone didn't yield one.
        if (!s.temp_c.has_value()) {
            s.temp_c = ReadQuickOemCpuTempC(brand);
        }

        // Check NVML briefly every ~1 second (every 4th sample) to keep overhead minimal.
        if ((samples.size() % 4) == 0) {
            auto gpus = CollectNvmlGpus();
            for (const auto& g : gpus) {
                if (!g.present) continue;
                s.nvml_throttle_reasons |= g.throttle_reasons;
                if (g.enforced_limit_w.has_value()) {
                    if (!s.nvml_enforced_limit_w.has_value() ||
                        *g.enforced_limit_w < *s.nvml_enforced_limit_w) {
                        s.nvml_enforced_limit_w = *g.enforced_limit_w;
                    }
                }
            }
        }

        samples.push_back(s);

        int pct = static_cast<int>(std::min(100.0, (elapsed / kDurationSec) * 100.0));
        if (progress_cb) {
            progress_cb(pct, "Running controlled CPU load probe...");
        }

        if (elapsed >= kDurationSec) break;
        if (cancel_flag && cancel_flag->load(std::memory_order_relaxed)) break;
    }

    stop_workers.store(true, std::memory_order_relaxed);
    for (auto& t : workers) {
        if (t.joinable()) t.join();
    }

    if (progress_cb) {
        progress_cb(100, "Load probe complete.");
    }

    return ClassifyLoadProbe(samples, base_mhz);
}

} // namespace plc::win
