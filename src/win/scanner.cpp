#include "scanner.h"
#include "probes.h"
#include "win_common.h"
#include "../core/analyzer.h"

namespace plc::win {

DiagnosticReport RunFullScan(std::function<void(const char* status)> status_cb) {
    DiagnosticReport report;
    report.timestamp_iso = FormatNowIsoUtc();

    if (status_cb) status_cb("Reading system identity...");
    report.identity = CollectSystemIdentity();

    if (status_cb) status_cb("Checking Windows power settings & PDH counters...");
    report.win_power = CollectWindowsPowerSnapshot();

    if (status_cb) status_cb("Scanning Windows Event Log (Event ID 37)...");
    report.event_log = CollectEventLogSummary();

    if (status_cb) status_cb("Checking NVIDIA GPU power limits (NVML)...");
    report.gpus = CollectNvmlGpus();

    if (report.identity.brand == OemBrand::Lenovo) {
        if (status_cb) status_cb("Probing Lenovo WMI & BIOS power interfaces...");
        report.lenovo = CollectLenovoProbeData(report.identity.brand);
    } else if (report.identity.brand == OemBrand::Asus) {
        if (status_cb) status_cb("Probing ASUS ATKACPI / WMI power interfaces...");
        report.asus = CollectAsusProbeData(report.identity.brand);
    } else {
        // Still probe OEM interfaces quickly in case of rebadged/white-label hardware.
        if (status_cb) status_cb("Checking for OEM power interfaces...");
        report.asus = CollectAsusProbeData(report.identity.brand);
        report.lenovo = CollectLenovoProbeData(report.identity.brand);
    }

    if (status_cb) status_cb("Analyzing findings...");
    AnalyzeSystem(report);
    return report;
}

DiagnosticReport RunLoadProbeAndReanalyze(
    DiagnosticReport existing_report,
    std::atomic<bool>* cancel_flag,
    std::function<void(int percent, const char* status)> progress_cb) {
    double base_mhz = 0.0;
    if (existing_report.win_power.proc_info_max_mhz.has_value()) {
        base_mhz = static_cast<double>(*existing_report.win_power.proc_info_max_mhz);
    } else if (existing_report.win_power.processor_freq_mhz.has_value()) {
        base_mhz = *existing_report.win_power.processor_freq_mhz;
    }

    existing_report.load_probe = RunControlledLoadProbe(
        existing_report.identity.brand,
        base_mhz,
        cancel_flag,
        std::move(progress_cb));

    AnalyzeSystem(existing_report);
    return existing_report;
}

} // namespace plc::win
