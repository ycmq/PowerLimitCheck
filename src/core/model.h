#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace plc {

enum class OemBrand {
    Unknown,
    Lenovo,
    Asus,
    Other
};

enum class LenovoFamily {
    Unknown,
    ThinkPad,
    ThinkBook,
    Legion,
    LOQ,
    IdeaPadYoga,
    Other
};

enum class Severity {
    Ok,
    Info,
    Warning,
    Critical
};

enum class VerdictLevel {
    FullPerformance,
    BalancedOemMode,
    WindowsOrBatteryLimited,
    OemPowerLimited,
    Inconclusive
};

enum class LoadClassification {
    NotRun,
    HealthyFullSpeed,
    OemPowerOrFirmwareCap,
    SustainedPowerDroop,
    ThermalThrottling
};

struct SystemIdentity {
    std::string manufacturer;
    std::string model;
    std::string system_family;
    std::string bios_version;
    std::string cpu_name;
    int logical_cores = 0;
    bool is_admin = false;
    OemBrand brand = OemBrand::Unknown;
    LenovoFamily lenovo_family = LenovoFamily::Unknown;
};

struct WindowsPowerSnapshot {
    bool query_ok = false;

    std::optional<bool> ac_online;
    std::optional<int> battery_percent;
    std::optional<bool> energy_saver_active;

    std::string active_plan_guid;
    std::string active_plan_name;
    std::string effective_overlay_guid;
    std::string effective_overlay_name;
    std::string actual_overlay_guid;

    std::optional<uint32_t> proc_throttle_max_pct;
    std::optional<uint32_t> proc_throttle_max_hetero_pct;
    std::optional<uint32_t> boost_mode;
    std::optional<uint32_t> max_freq_mhz;
    std::optional<uint32_t> epp_value;
    std::optional<uint32_t> cooling_policy_active;

    std::optional<uint32_t> proc_info_max_mhz;
    std::optional<uint32_t> proc_info_min_mhz_limit;
    std::optional<uint32_t> proc_info_max_mhz_limit;
    bool any_core_mhz_capped = false;

    bool pdh_ok = false;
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

struct Event37Record {
    int64_t timestamp_epoch_sec = 0;
    std::string timestamp_iso;
    int duration_sec = 0;
};

struct EventLogSummary {
    bool access_ok = false;
    int total_event37_count = 0;
    int post_boot_event37_count = 0;
    int max_duration_sec = 0;
    std::string most_recent_timestamp;
    int boot_count_7d = 0;
};

struct NvmlGpuSnapshot {
    bool present = false;
    std::string name;
    std::optional<int> temp_c;
    std::optional<double> power_draw_w;
    std::optional<double> default_limit_w;
    std::optional<double> current_limit_w;
    std::optional<double> enforced_limit_w;
    std::optional<double> min_limit_w;
    std::optional<double> max_limit_w;
    uint64_t throttle_reasons = 0;
};

struct PowerLimitSpec {
    std::optional<int> cur;
    std::optional<int> active_mode_default;
    std::optional<int> perf_mode_default;
    std::optional<int> max_value;

    bool has_any() const {
        return cur.has_value() || active_mode_default.has_value() ||
               perf_mode_default.has_value() || max_value.has_value();
    }
};

struct LenovoServices {
    bool lits_svc = false;
    bool vantage_svc = false;
    bool imcontroller_svc = false;
    bool pm_svc = false;
    bool intel_ipf_svc = false;
    bool intel_dptf_svc = false;
};

struct LenovoProbeData {
    bool gamezone_available = false;
    bool smart_fan_supported = false;
    std::optional<int> smart_fan_mode_raw;
    std::optional<int> real_thermal_mode_raw;
    std::optional<int> ac_fit_for_oc;
    std::optional<int> power_charge_mode;
    std::optional<int> igpu_mode_raw;
    std::optional<int> cpu_temp_c;
    std::optional<int> gpu_temp_c;

    bool other_method_available = false;
    bool v1_method_available = false;
    bool access_denied = false;

    // ThinkPad / ThinkBook Lenovo Intelligent Thermal Solution (LITSSVC) registry state
    bool lits_key_present = false;
    std::optional<uint32_t> lits_psc_current_setting; // HKLM\...\LITSSVC\IC\PSC\CurrentSetting (2=EnergySaving, 3=PowerSaver, 5=Balanced, 7=HighPerf)
    std::optional<uint32_t> lits_msc_flag;            // HKLM\...\LITSSVC\IC\CONFIG\MSC

    PowerLimitSpec cpu_pl1_spl;
    PowerLimitSpec cpu_pl2_sppt;
    PowerLimitSpec cpu_fppt;
    PowerLimitSpec cpu_cross_load;
    PowerLimitSpec cpu_temp_limit;
    PowerLimitSpec gpu_ctgp;
    PowerLimitSpec gpu_ppab_boost;
    PowerLimitSpec gpu_temp_limit;

    std::vector<std::pair<std::string, std::string>> bios_settings;
    LenovoServices services_running;
    bool energy_drv_present = false;
};

struct AsusServices {
    bool armoury_crate_svc = false;
    bool asus_optimization_svc = false;
    bool asus_system_analysis_svc = false;
    bool intel_ipf_svc = false;
    bool intel_dptf_svc = false;
};

struct AsusProbeData {
    bool atkacpi_connected = false;
    bool wmi_fallback_used = false;
    bool access_denied = false;

    std::optional<int> rog_perf_mode_raw;     // 0x00120075
    std::optional<int> vivo_perf_mode_raw;    // 0x00110019
    std::optional<int> charger_mode_raw;      // 0x0012006C
    std::optional<int> power_saving_raw;      // 0x00090032
    std::optional<int> gpu_eco_raw;           // 0x00090020 or 0x00090120

    std::optional<int> ppt_spl_w;             // 0x001200A3
    std::optional<int> ppt_sppt_w;            // 0x001200A0
    std::optional<int> ppt_fppt_w;            // 0x001200C1
    std::optional<int> ppt_cpu_b0_w;          // 0x001200B0
    std::optional<int> ppt_total_b1_w;        // 0x001200B1
    std::optional<int> gpu_base_w;            // 0x00120099
    std::optional<int> gpu_add_w;             // 0x00120098
    std::optional<int> gpu_boost_w;           // 0x001200C0
    std::optional<int> cpu_temp_c;            // 0x00120094
    std::optional<int> gpu_temp_c;            // 0x00120097
    std::optional<int> cpu_fan_rpm;           // 0x00110013
    std::optional<int> gpu_fan_rpm;           // 0x00110014
    std::optional<int> active_p_cores;        // 0x001200D2 low byte
    std::optional<int> active_e_cores;        // 0x001200D2 high byte
    std::optional<int> max_p_cores;           // 0x001200D3 low byte
    std::optional<int> max_e_cores;           // 0x001200D3 high byte

    AsusServices services_running;
};

struct LoadSample {
    double elapsed_sec = 0.0;
    std::optional<double> effective_mhz;
    std::optional<double> pct_performance_limit;
    std::optional<uint64_t> perf_limit_flags;
    bool mhz_limit_capped = false;
    std::optional<double> temp_c;
    std::optional<double> passive_thermal_limit_pct;
    std::optional<double> nvml_enforced_limit_w;
    uint64_t nvml_throttle_reasons = 0;
};

struct LoadProbeResult {
    bool ran = false;
    double duration_sec = 0.0;
    int sample_count = 0;
    double base_mhz = 0.0;
    double burst_avg_mhz = 0.0;
    double sustained_avg_mhz = 0.0;
    std::optional<double> min_perf_limit_pct;
    bool any_perf_limit_flags = false;
    bool any_mhz_limit_cap = false;
    std::optional<double> max_temp_c;
    std::optional<double> min_passive_thermal_limit_pct;
    std::optional<double> nvml_enforced_limit_w;
    uint64_t nvml_throttle_reasons = 0;
    LoadClassification classification = LoadClassification::NotRun;
};

struct Finding {
    Severity severity = Severity::Info;
    std::string category;
    std::string title;
    std::string observed;
    std::string expected;
    std::string explanation;
    std::string remediation;
};

struct DiagnosticReport {
    std::string timestamp_iso;
    SystemIdentity identity;
    WindowsPowerSnapshot win_power;
    EventLogSummary event_log;
    std::vector<NvmlGpuSnapshot> gpus;
    LenovoProbeData lenovo;
    AsusProbeData asus;
    LoadProbeResult load_probe;

    VerdictLevel verdict = VerdictLevel::Inconclusive;
    std::string verdict_headline;
    std::string verdict_summary;
    std::string top_remediation;

    std::string oem_profile_label = "Unknown";
    std::string power_source_label = "Unknown";
    std::string cpu_limit_label = "Unknown";
    std::string gpu_limit_label = "Unknown";

    std::vector<Finding> findings;
    bool needs_admin_hint = false;
};

inline const char* OemBrandToString(OemBrand b) {
    switch (b) {
        case OemBrand::Lenovo: return "Lenovo";
        case OemBrand::Asus:   return "ASUS";
        case OemBrand::Other:  return "Other";
        default:               return "Unknown";
    }
}

inline const char* LenovoFamilyToString(LenovoFamily f) {
    switch (f) {
        case LenovoFamily::ThinkPad:    return "ThinkPad";
        case LenovoFamily::ThinkBook:   return "ThinkBook";
        case LenovoFamily::Legion:      return "Legion";
        case LenovoFamily::LOQ:         return "LOQ";
        case LenovoFamily::IdeaPadYoga: return "IdeaPad/Yoga";
        case LenovoFamily::Other:       return "Lenovo";
        default:                        return "Unknown";
    }
}

inline const char* SeverityToString(Severity s) {
    switch (s) {
        case Severity::Critical: return "CRITICAL";
        case Severity::Warning:  return "WARNING";
        case Severity::Info:     return "INFO";
        case Severity::Ok:       return "OK";
    }
    return "INFO";
}

inline const char* VerdictLevelToString(VerdictLevel v) {
    switch (v) {
        case VerdictLevel::FullPerformance:         return "FULL_PERFORMANCE";
        case VerdictLevel::BalancedOemMode:         return "BALANCED_OEM_MODE";
        case VerdictLevel::WindowsOrBatteryLimited: return "WINDOWS_OR_BATTERY_LIMITED";
        case VerdictLevel::OemPowerLimited:         return "OEM_POWER_LIMITED";
        case VerdictLevel::Inconclusive:            return "INCONCLUSIVE";
    }
    return "INCONCLUSIVE";
}

inline const char* LoadClassificationToString(LoadClassification c) {
    switch (c) {
        case LoadClassification::NotRun:                return "NOT_RUN";
        case LoadClassification::HealthyFullSpeed:      return "HEALTHY_FULL_SPEED";
        case LoadClassification::OemPowerOrFirmwareCap: return "OEM_POWER_OR_FIRMWARE_CAP";
        case LoadClassification::SustainedPowerDroop:   return "SUSTAINED_POWER_DROOP";
        case LoadClassification::ThermalThrottling:     return "THERMAL_THROTTLING";
    }
    return "NOT_RUN";
}

} // namespace plc
