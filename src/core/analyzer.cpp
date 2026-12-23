#include "analyzer.h"
#include "decoders.h"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <sstream>

namespace plc {

namespace {

std::string FmtDouble(double v, int decimals = 1) {
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(decimals) << v;
    return oss.str();
}

std::string JoinStrings(const std::vector<std::string>& items, const char* sep) {
    std::string out;
    for (size_t i = 0; i < items.size(); ++i) {
        if (i > 0) out += sep;
        out += items[i];
    }
    return out;
}

int SeverityRank(Severity s) {
    switch (s) {
        case Severity::Critical: return 0;
        case Severity::Warning:  return 1;
        case Severity::Info:     return 2;
        case Severity::Ok:       return 3;
    }
    return 4;
}

void CheckLenovoLimit(
    std::vector<Finding>& findings,
    const std::string& label,
    const char* unit,
    const PowerLimitSpec& spec,
    const std::string& active_mode_name,
    bool& any_reduced_below_perf,
    std::string& cpu_note,
    bool is_gpu) {
    if (!spec.has_any()) return;

    std::ostringstream obs;
    if (spec.cur.has_value()) {
        obs << *spec.cur << " " << unit;
    } else if (spec.active_mode_default.has_value()) {
        obs << *spec.active_mode_default << " " << unit << " (default)";
    } else {
        obs << "Unavailable";
    }

    std::ostringstream exp;
    if (spec.perf_mode_default.has_value()) {
        exp << *spec.perf_mode_default << " " << unit << " (Perf default)";
        if (spec.max_value.has_value() && *spec.max_value > *spec.perf_mode_default) {
            exp << ", max " << *spec.max_value << " " << unit;
        }
    } else if (spec.active_mode_default.has_value()) {
        exp << *spec.active_mode_default << " " << unit << " (Active default)";
        if (spec.max_value.has_value()) {
            exp << ", max " << *spec.max_value << " " << unit;
        }
    } else if (spec.max_value.has_value()) {
        exp << "Max " << *spec.max_value << " " << unit;
    } else {
        exp << "No baseline";
    }

    const std::optional<int> active_val = spec.cur.has_value() ? spec.cur : spec.active_mode_default;

    if (active_val.has_value() && spec.perf_mode_default.has_value() && *spec.perf_mode_default > 0) {
        double ratio = static_cast<double>(*active_val) / static_cast<double>(*spec.perf_mode_default);
        if (ratio < 0.90) {
            any_reduced_below_perf = true;
            int pct_lower = static_cast<int>(std::round((1.0 - ratio) * 100.0));
            findings.push_back({
                Severity::Critical,
                is_gpu ? "Lenovo GPU" : "Lenovo CPU",
                label + " reduced vs Performance mode",
                obs.str(),
                exp.str(),
                "The active " + label + " (" + std::to_string(*active_val) + " " + unit + ") is " +
                    std::to_string(pct_lower) + "% lower than this laptop's Performance mode default (" +
                    std::to_string(*spec.perf_mode_default) + " " + unit +
                    "). Current Smart Fan profile: " + active_mode_name + ".",
                "Switch Lenovo power mode to Performance (Fn+Q or Lenovo Vantage / Legion Toolkit) while plugged into the original high-wattage AC adapter."
            });
            if (!is_gpu && cpu_note.empty()) {
                cpu_note = std::to_string(*active_val) + "W / " + std::to_string(*spec.perf_mode_default) + "W";
            }
            return;
        }
    } else if (spec.cur.has_value() && spec.active_mode_default.has_value() && *spec.active_mode_default > 0) {
        double ratio = static_cast<double>(*spec.cur) / static_cast<double>(*spec.active_mode_default);
        if (ratio < 0.90) {
            findings.push_back({
                Severity::Critical,
                is_gpu ? "Lenovo GPU" : "Lenovo CPU",
                label + " reduced below active mode default",
                obs.str(),
                exp.str(),
                "The current " + label + " is more than 10% below the firmware default for the active profile (" +
                    active_mode_name + ").",
                "Check Lenovo Vantage / Legion Toolkit custom mode limits, charger wattage, or EC state (power cycle if stuck)."
            });
            if (!is_gpu && cpu_note.empty()) {
                cpu_note = std::to_string(*spec.cur) + "W / " + std::to_string(*spec.active_mode_default) + "W";
            }
            return;
        }
    }

    findings.push_back({
        Severity::Ok,
        is_gpu ? "Lenovo GPU" : "Lenovo CPU",
        label,
        obs.str(),
        exp.str(),
        "Firmware power/thermal limit is reported at or near the Performance mode baseline.",
        "No action needed."
    });
    if (!is_gpu && cpu_note.empty() && active_val.has_value()) {
        cpu_note = std::to_string(*active_val) + " " + unit;
    }
}

} // namespace

LoadProbeResult ClassifyLoadProbe(const std::vector<LoadSample>& samples, double base_mhz) {
    LoadProbeResult res;
    res.ran = true;
    res.sample_count = static_cast<int>(samples.size());
    res.base_mhz = base_mhz;

    if (samples.empty()) {
        res.classification = LoadClassification::NotRun;
        res.ran = false;
        return res;
    }

    double max_elapsed = samples.back().elapsed_sec;
    for (const auto& s : samples) {
        if (s.elapsed_sec > max_elapsed) max_elapsed = s.elapsed_sec;
        if (s.pct_performance_limit.has_value()) {
            if (!res.min_perf_limit_pct.has_value() || *s.pct_performance_limit < *res.min_perf_limit_pct) {
                res.min_perf_limit_pct = *s.pct_performance_limit;
            }
        }
        if (s.perf_limit_flags.has_value() && *s.perf_limit_flags != 0) {
            res.any_perf_limit_flags = true;
        }
        if (s.mhz_limit_capped) {
            res.any_mhz_limit_cap = true;
        }
        if (s.temp_c.has_value()) {
            if (!res.max_temp_c.has_value() || *s.temp_c > *res.max_temp_c) {
                res.max_temp_c = *s.temp_c;
            }
        }
        if (s.passive_thermal_limit_pct.has_value()) {
            if (!res.min_passive_thermal_limit_pct.has_value() ||
                *s.passive_thermal_limit_pct < *res.min_passive_thermal_limit_pct) {
                res.min_passive_thermal_limit_pct = *s.passive_thermal_limit_pct;
            }
        }
        if (s.nvml_enforced_limit_w.has_value()) {
            if (!res.nvml_enforced_limit_w.has_value() ||
                *s.nvml_enforced_limit_w < *res.nvml_enforced_limit_w) {
                res.nvml_enforced_limit_w = *s.nvml_enforced_limit_w;
            }
        }
        res.nvml_throttle_reasons |= s.nvml_throttle_reasons;
    }
    res.duration_sec = max_elapsed;

    // Split into burst window (first ~1.5s) and sustained window (last ~3s)
    double burst_end = (max_elapsed >= 4.0) ? 1.5 : std::max(0.5, max_elapsed * 0.35);
    double sustained_start = (max_elapsed >= 4.5) ? (max_elapsed - 3.0) : (max_elapsed * 0.5);

    double burst_sum = 0.0;
    int burst_cnt = 0;
    double sust_sum = 0.0;
    int sust_cnt = 0;

    for (const auto& s : samples) {
        if (!s.effective_mhz.has_value() || *s.effective_mhz <= 0.0) continue;
        if (s.elapsed_sec <= burst_end) {
            burst_sum += *s.effective_mhz;
            ++burst_cnt;
        }
        if (s.elapsed_sec >= sustained_start) {
            sust_sum += *s.effective_mhz;
            ++sust_cnt;
        }
    }

    if (burst_cnt == 0 && sust_cnt == 0) {
        // Fallback if no frequency telemetry was available
        res.burst_avg_mhz = 0.0;
        res.sustained_avg_mhz = 0.0;
    } else {
        if (burst_cnt == 0) {
            burst_sum = sust_sum;
            burst_cnt = sust_cnt;
        }
        if (sust_cnt == 0) {
            sust_sum = burst_sum;
            sust_cnt = burst_cnt;
        }
        res.burst_avg_mhz = burst_sum / burst_cnt;
        res.sustained_avg_mhz = sust_sum / sust_cnt;
    }

    const bool thermal_gpu =
        (res.nvml_throttle_reasons & (kNvmlThrottleSwThermalSlowdown | kNvmlThrottleHwThermalSlowdown)) != 0;
    const bool thermal_hit =
        (res.max_temp_c.has_value() && *res.max_temp_c >= 90.0) ||
        (res.min_passive_thermal_limit_pct.has_value() && *res.min_passive_thermal_limit_pct < 100.0) ||
        thermal_gpu;

    const bool is_cool = !res.max_temp_c.has_value() || *res.max_temp_c < 85.0;
    const bool power_brake_gpu = (res.nvml_throttle_reasons & kNvmlThrottleHwPowerBrakeSlowdown) != 0;
    const bool perf_limit_low = res.min_perf_limit_pct.has_value() && *res.min_perf_limit_pct < 95.0;
    const bool below_75_base = (base_mhz > 0.0 && res.sustained_avg_mhz > 0.0 &&
                                res.sustained_avg_mhz < base_mhz * 0.75);

    if (thermal_hit) {
        res.classification = LoadClassification::ThermalThrottling;
    } else if ((below_75_base || perf_limit_low || res.any_mhz_limit_cap || power_brake_gpu) && is_cool) {
        res.classification = LoadClassification::OemPowerOrFirmwareCap;
    } else if (base_mhz > 0.0 &&
               res.burst_avg_mhz > base_mhz * 1.10 &&
               res.sustained_avg_mhz >= base_mhz * 0.75 &&
               res.sustained_avg_mhz < base_mhz * 0.99 &&
               is_cool) {
        res.classification = LoadClassification::SustainedPowerDroop;
    } else if (perf_limit_low || res.any_mhz_limit_cap || below_75_base) {
        // Temperature was between 85°C and 89.9°C while capped/reduced.
        res.classification = LoadClassification::ThermalThrottling;
    } else {
        res.classification = LoadClassification::HealthyFullSpeed;
    }

    return res;
}

void AnalyzeSystem(DiagnosticReport& report) {
    report.findings.clear();
    report.needs_admin_hint = false;

    const auto& wp = report.win_power;
    const auto& id = report.identity;

    bool has_oem_balanced = false;
    bool has_oem_probe = false;
    bool any_critical_oem = false;
    bool any_win_or_battery = false;

    std::string oem_profile = "Not detected";
    std::string power_source = "Unknown";
    std::string cpu_limit_summary = "No cap detected";
    std::string gpu_limit_summary = "No discrete GPU / OK";

    // ------------------------------------------------------------------
    // 1. Power Source / Battery / Energy Saver
    // ------------------------------------------------------------------
    if (wp.ac_online.has_value()) {
        std::string pct_str = wp.battery_percent.has_value()
                                  ? (" (" + std::to_string(*wp.battery_percent) + "% battery)")
                                  : "";
        if (*wp.ac_online) {
            power_source = "AC Online" + pct_str;
            report.findings.push_back({
                Severity::Ok,
                "Power Source",
                "AC power adapter connected",
                "Online" + pct_str,
                "AC Online",
                "The laptop reports mains AC power connected.",
                "No action needed."
            });
        } else {
            any_win_or_battery = true;
            power_source = "On Battery" + pct_str;
            report.findings.push_back({
                Severity::Warning,
                "Power Source",
                "Running on battery (DC)",
                "Battery" + pct_str,
                "AC Online",
                "Laptops automatically lower CPU/GPU power limits on battery power to prevent brownouts and extend runtime.",
                "Connect the original AC charger and re-scan to measure plugged-in performance limits."
            });
        }
    }

    if (wp.energy_saver_active.has_value() && *wp.energy_saver_active) {
        any_win_or_battery = true;
        report.findings.push_back({
            Severity::Warning,
            "Windows Power",
            "Windows Battery / Energy Saver active",
            "Enabled",
            "Disabled",
            "Windows Energy Saver throttles background activity, clock boost behavior, and power budgets.",
            "Turn off Battery Saver / Energy Saver in Windows Quick Settings or Settings > System > Power & battery."
        });
    }

    // ------------------------------------------------------------------
    // 2. Windows Power Plan, Overlay & Processor Policy
    // ------------------------------------------------------------------
    if (!wp.active_plan_guid.empty()) {
        std::string plan_name = wp.active_plan_name.empty()
                                    ? DecodePlanGuidFallback(wp.active_plan_guid)
                                    : wp.active_plan_name;
        std::string plan_lower = ToLowerAscii(plan_name);
        if (plan_lower.find("power saver") != std::string::npos ||
            NormalizeGuid(wp.active_plan_guid) == "a1841308-3541-4fab-bc81-f71556f20b4a") {
            any_win_or_battery = true;
            report.findings.push_back({
                Severity::Warning,
                "Windows Power",
                "Windows Power Saver plan active",
                plan_name,
                "Balanced or High Performance",
                "The legacy Power Saver plan lowers processor responsiveness and maximum boost limits.",
                "Switch to the Balanced plan (with Best Performance overlay) in Control Panel > Power Options."
            });
        } else {
            report.findings.push_back({
                Severity::Ok,
                "Windows Power",
                "Windows active power plan",
                plan_name,
                "Balanced / High Performance",
                "The active base Windows power plan does not force Power Saver mode.",
                "No action needed."
            });
        }
    }

    if (!wp.effective_overlay_guid.empty() || !wp.effective_overlay_name.empty()) {
        std::string ov_name = wp.effective_overlay_name.empty()
                                  ? DecodeOverlayGuid(wp.effective_overlay_guid)
                                  : wp.effective_overlay_name;
        if (ov_name == "Best Power Efficiency") {
            any_win_or_battery = true;
            report.findings.push_back({
                Severity::Warning,
                "Windows Power",
                "Windows power mode set to Best Power Efficiency",
                ov_name,
                "Balanced or Best Performance",
                "On modern Lenovo and ASUS laptops, OEM thermal drivers couple the Windows power overlay directly to lower CPU/GPU EPP and power targets.",
                "Open Windows Settings > System > Power & battery > Power mode and choose Balanced or Best performance."
            });
        } else {
            report.findings.push_back({
                Severity::Ok,
                "Windows Power",
                "Windows effective power mode",
                ov_name,
                "Balanced or Best Performance",
                "Windows power slider / overlay mode is not forcing Best Power Efficiency.",
                "No action needed."
            });
        }
    }

    if (wp.boost_mode.has_value()) {
        std::string bm = DecodeBoostMode(*wp.boost_mode);
        if (*wp.boost_mode == 0) {
            any_win_or_battery = true;
            report.findings.push_back({
                Severity::Warning,
                "Windows CPU",
                "Processor performance boost mode disabled",
                bm,
                "Enabled / Aggressive",
                "Turbo boost is disabled in the active Windows power plan, capping the CPU at or below base clock.",
                "Re-enable Processor performance boost mode in Advanced Power Settings (or run powercfg /setacvalueindex ...)."
            });
        } else {
            report.findings.push_back({
                Severity::Ok,
                "Windows CPU",
                "Processor performance boost mode",
                bm,
                "Not Disabled",
                "CPU turbo boost policy is enabled in the active Windows power plan.",
                "No action needed."
            });
        }
    }

    if (wp.proc_throttle_max_pct.has_value() && *wp.proc_throttle_max_pct < 100) {
        any_win_or_battery = true;
        report.findings.push_back({
            Severity::Warning,
            "Windows CPU",
            "Maximum processor state capped below 100%",
            std::to_string(*wp.proc_throttle_max_pct) + "%",
            "100%",
            "Windows power plan caps CPU P-state ceiling below 100%, which often disables turbo boost completely.",
            "Set Maximum processor state to 100% in Control Panel > Power Options > Change plan settings > Advanced."
        });
    }
    if (wp.proc_throttle_max_hetero_pct.has_value() && *wp.proc_throttle_max_hetero_pct < 100) {
        any_win_or_battery = true;
        report.findings.push_back({
            Severity::Warning,
            "Windows CPU",
            "Hybrid P-core maximum processor state capped",
            std::to_string(*wp.proc_throttle_max_hetero_pct) + "%",
            "100%",
            "Windows caps performance-class (Class 1) cores below 100% in the active power plan.",
            "Restore Windows Balanced power plan defaults or set PROCTHROTTLEMAX1 to 100%."
        });
    }

    if (wp.max_freq_mhz.has_value() && *wp.max_freq_mhz > 0) {
        any_win_or_battery = true;
        report.findings.push_back({
            Severity::Warning,
            "Windows CPU",
            "Hard maximum processor frequency cap set",
            std::to_string(*wp.max_freq_mhz) + " MHz",
            "0 MHz (Unlimited)",
            "PROCFREQMAX is explicitly capping CPU clock frequency in the active Windows power plan.",
            "Set 'Maximum processor frequency' to 0 MHz (unlimited) in Power Options or via powercfg."
        });
    }

    if (wp.cooling_policy_active.has_value() && *wp.cooling_policy_active == 0 &&
        wp.ac_online.value_or(true)) {
        any_win_or_battery = true;
        report.findings.push_back({
            Severity::Warning,
            "Windows CPU",
            "System cooling policy set to Passive on AC",
            "Passive (0)",
            "Active (1)",
            "Passive cooling slows the CPU down before ramping fans up when plugged into AC power.",
            "Set System cooling policy to Active for Plugged in under Power Options > Advanced > Processor power management."
        });
    }

    if (wp.epp_value.has_value() && *wp.epp_value >= 70) {
        any_win_or_battery = true;
        report.findings.push_back({
            Severity::Warning,
            "Windows CPU",
            "Energy Performance Preference (EPP) heavily favors efficiency",
            std::to_string(*wp.epp_value) + " / 100",
            "< 70 (ideally 0-35 for max perf)",
            "High EPP values instruct hardware speed shift / CPPC to stay at lower clocks longer and resist boosting.",
            "Switch Windows power mode to Balanced or Best performance (or lower PERFEPP)."
        });
    }

    // ------------------------------------------------------------------
    // 3. CallNtPowerInformation & PDH Runtime Telemetry
    // ------------------------------------------------------------------
    const bool thermal_zone_throttling =
        (wp.thermal_zone_min_passive_limit.has_value() && *wp.thermal_zone_min_passive_limit < 100.0) ||
        (wp.thermal_zone_max_temp_c.has_value() && *wp.thermal_zone_max_temp_c >= 90.0);

    if (thermal_zone_throttling) {
        std::ostringstream obs;
        if (wp.thermal_zone_min_passive_limit.has_value() && *wp.thermal_zone_min_passive_limit < 100.0) {
            obs << "Passive Limit " << FmtDouble(*wp.thermal_zone_min_passive_limit, 0) << "%";
        }
        if (wp.thermal_zone_max_temp_c.has_value()) {
            if (obs.tellp() > 0) obs << ", ";
            obs << FmtDouble(*wp.thermal_zone_max_temp_c, 0) << " C";
        }
        report.findings.push_back({
            Severity::Warning,
            "Thermal",
            "ACPI thermal zone passive throttling / high temp",
            obs.str(),
            "Passive Limit 100%, < 90 C",
            "Windows reports an ACPI thermal zone actively throttling or at >= 90 C. Performance drops here are thermal rather than a quiet power preset.",
            "Clean cooling vents/fans, improve airflow, or run the laptop on a raised hard surface."
        });
    }

    if (wp.proc_info_max_mhz.has_value() && wp.proc_info_max_mhz_limit.has_value() &&
        *wp.proc_info_max_mhz > 0) {
        double ratio = static_cast<double>(*wp.proc_info_max_mhz_limit) /
                       static_cast<double>(*wp.proc_info_max_mhz);
        if (ratio < 0.95 || wp.any_core_mhz_capped) {
            if (thermal_zone_throttling) {
                report.findings.push_back({
                    Severity::Warning,
                    "CPU Runtime",
                    "OS reports capped CPU MhzLimit (during thermal limit)",
                    std::to_string(*wp.proc_info_max_mhz_limit) + " / " + std::to_string(*wp.proc_info_max_mhz) + " MHz",
                    std::to_string(*wp.proc_info_max_mhz) + " MHz",
                    "CallNtPowerInformation(ProcessorInformation) reports a reduced MhzLimit while ACPI thermal zones are active.",
                    "Address cooling/airflow first, then re-check whether MhzLimit returns to MaxMhz."
                });
            } else {
                any_critical_oem = true;
                cpu_limit_summary = "MhzLimit " + std::to_string(*wp.proc_info_max_mhz_limit) +
                                    " / " + std::to_string(*wp.proc_info_max_mhz) + " MHz";
                report.findings.push_back({
                    Severity::Critical,
                    "CPU Runtime",
                    "Firmware/OS capping CPU MhzLimit below MaxMhz",
                    std::to_string(*wp.proc_info_max_mhz_limit) + " / " + std::to_string(*wp.proc_info_max_mhz) + " MHz",
                    std::to_string(*wp.proc_info_max_mhz) + " MHz",
                    "CallNtPowerInformation(ProcessorInformation) shows one or more logical processors have MhzLimit below 95% of MaxMhz without active thermal-zone throttling. This is a classic signature of an OEM power/EC cap or external PROCHOT limit.",
                    "Check OEM performance mode (Fn+Q / Armoury Crate / G-Helper), verify charger wattage, or test an EC power reset."
                });
            }
        }
    }

    if (wp.pdh_ok) {
        if (wp.pct_performance_limit.has_value() && *wp.pct_performance_limit < 95.0) {
            if (thermal_zone_throttling) {
                report.findings.push_back({
                    Severity::Warning,
                    "CPU Runtime",
                    "PDH % Performance Limit reduced (thermal)",
                    FmtDouble(*wp.pct_performance_limit, 0) + "%",
                    "100%",
                    "Windows performance counter reports CPU capacity capped below 95% while an ACPI thermal zone is throttling.",
                    "Check cooling vents and temperatures."
                });
            } else {
                any_critical_oem = true;
                cpu_limit_summary = "PDH Limit " + FmtDouble(*wp.pct_performance_limit, 0) + "%";
                report.findings.push_back({
                    Severity::Critical,
                    "CPU Runtime",
                    "PDH % Performance Limit capped below 95%",
                    FmtDouble(*wp.pct_performance_limit, 0) + "%" +
                        (wp.perf_limit_flags.has_value() ? (" (Flags 0x" + [&]() {
                            std::ostringstream s; s << std::hex << *wp.perf_limit_flags; return s.str();
                        }() + ")") : ""),
                    "100% (Flags 0x0)",
                    "Windows Processor Information counter reports an active performance ceiling below 95% with no thermal-zone passive limit detected.",
                    "Check OEM power mode, power adapter rating, and background OEM services (Vantage/Armoury Crate/DPTF)."
                });
            }
        } else if (wp.perf_limit_flags.has_value() && *wp.perf_limit_flags != 0) {
            std::ostringstream hex;
            hex << "0x" << std::hex << *wp.perf_limit_flags;
            report.findings.push_back({
                Severity::Warning,
                "CPU Runtime",
                "PDH Performance Limit Flags non-zero",
                "Flags " + hex.str() +
                    (wp.pct_performance_limit.has_value()
                         ? (", " + FmtDouble(*wp.pct_performance_limit, 0) + "%")
                         : ""),
                "Flags 0x0",
                "Windows reports non-zero CPU Performance Limit Flags (meaning is inferred from PEP limit reasons and is not officially documented per bit).",
                "Run the 6s Load Probe to confirm whether real clock speed is held back under load."
            });
        } else if (wp.pct_performance_limit.has_value()) {
            std::ostringstream obs;
            obs << FmtDouble(*wp.pct_performance_limit, 0) << "% limit";
            if (wp.effective_mhz.has_value()) {
                obs << ", eff. " << FmtDouble(*wp.effective_mhz, 0) << " MHz";
            }
            report.findings.push_back({
                Severity::Ok,
                "CPU Runtime",
                "PDH CPU performance limit healthy",
                obs.str(),
                "100% limit",
                "Windows Processor Information reports no active OS/firmware performance limit at snapshot time.",
                "No action needed."
            });
        }
    }

    // ------------------------------------------------------------------
    // 4. Event Log (Kernel-Processor-Power ID 37, boot-filtered)
    // ------------------------------------------------------------------
    if (report.event_log.access_ok) {
        const auto& el = report.event_log;
        if (el.post_boot_event37_count >= 3 ||
            (el.post_boot_event37_count >= 1 && el.max_duration_sec >= 60)) {
            any_critical_oem = true;
            std::ostringstream obs;
            obs << el.post_boot_event37_count << " post-boot event(s) in 7d (max "
                << el.max_duration_sec << "s)";
            report.findings.push_back({
                Severity::Critical,
                "Event Log",
                "Firmware repeatedly limiting CPU speed (Event ID 37)",
                obs.str(),
                "0 post-boot Event ID 37 warnings",
                "Windows logged Kernel-Processor-Power Event ID 37 ('speed limited by system firmware') more than 10 minutes after boot. Common causes: Quiet/Silent OEM mode, underpowered charger, EC cap, or sustained thermal limit.",
                "Verify OEM performance mode, inspect charger/USB-C PD wattage, and run the 6s Load Probe. Most recent: " +
                    (el.most_recent_timestamp.empty() ? "unknown" : el.most_recent_timestamp)
            });
        } else if (el.post_boot_event37_count > 0) {
            report.findings.push_back({
                Severity::Warning,
                "Event Log",
                "Occasional firmware speed limit logged (Event ID 37)",
                std::to_string(el.post_boot_event37_count) + " event(s) in 7d (max " +
                    std::to_string(el.max_duration_sec) + "s)",
                "0 post-boot Event ID 37 warnings",
                "A small number of brief Event ID 37 warnings appeared outside the 10-minute boot window.",
                "Monitor with the 6s Load Probe if you notice slowdowns."
            });
        } else if (el.total_event37_count > 0) {
            report.findings.push_back({
                Severity::Info,
                "Event Log",
                "Boot-time Event ID 37 ignored",
                std::to_string(el.total_event37_count) + " near-boot event(s) in 7d",
                "0 post-boot events",
                "All Event ID 37 entries occurred within 10 minutes of a system boot (Event 12), which is normal during initialization.",
                "No action needed."
            });
        } else {
            report.findings.push_back({
                Severity::Ok,
                "Event Log",
                "No firmware speed-limit events in past 7 days",
                "0 Event ID 37 warnings",
                "0 events",
                "No Kernel-Processor-Power Event ID 37 warnings were logged in the last 7 days.",
                "No action needed."
            });
        }
    }

    // ------------------------------------------------------------------
    // 5. NVIDIA NVML GPUs
    // ------------------------------------------------------------------
    bool any_gpu_found = false;
    bool any_gpu_cap = false;
    for (const auto& gpu : report.gpus) {
        if (!gpu.present) continue;
        any_gpu_found = true;

        std::string reasons_str;
        auto tags = DecodeNvmlThrottleReasons(gpu.throttle_reasons);
        if (!tags.empty()) reasons_str = JoinStrings(tags, ", ");

        if (gpu.throttle_reasons & kNvmlThrottleHwPowerBrakeSlowdown) {
            any_critical_oem = true;
            any_gpu_cap = true;
            gpu_limit_summary = "HW Power Brake active!";
            report.findings.push_back({
                Severity::Critical,
                "NVIDIA GPU",
                gpu.name + ": Hardware power brake slowdown active",
                "HwPowerBrakeSlowdown (" + reasons_str + ")",
                "No HwPowerBrakeSlowdown",
                "NVIDIA driver reports the external power brake signal is asserted by the laptop EC/firmware — typically triggered by an underpowered/faulty charger, battery issue, or EC power limit.",
                "Connect the original high-wattage barrel charger and ensure it is firmly seated. Avoid USB-C charging during heavy GPU loads."
            });
        }

        if (gpu.enforced_limit_w.has_value() && gpu.default_limit_w.has_value() &&
            *gpu.default_limit_w > 0.0) {
            double ratio = *gpu.enforced_limit_w / *gpu.default_limit_w;
            std::string obs = FmtDouble(*gpu.enforced_limit_w, 1) + " W enforced";
            std::string exp = FmtDouble(*gpu.default_limit_w, 1) + " W default";
            if (gpu.max_limit_w.has_value() && *gpu.max_limit_w > *gpu.default_limit_w) {
                exp += " (max " + FmtDouble(*gpu.max_limit_w, 1) + " W)";
            }

            if (ratio < 0.90) {
                any_critical_oem = true;
                any_gpu_cap = true;
                gpu_limit_summary = FmtDouble(*gpu.enforced_limit_w, 0) + "W / " +
                                    FmtDouble(*gpu.default_limit_w, 0) + "W";
                int pct_lower = static_cast<int>(std::round((1.0 - ratio) * 100.0));
                report.findings.push_back({
                    Severity::Critical,
                    "NVIDIA GPU",
                    gpu.name + ": Enforced TGP reduced below default",
                    obs,
                    exp,
                    "The driver-enforced GPU power limit is " + std::to_string(pct_lower) +
                        "% lower than the GPU's factory default limit. OEM Silent/Balanced modes and low-wattage chargers routinely impose this cap.",
                    "Switch OEM mode to Performance/Turbo and confirm the original AC adapter is connected."
                });
            } else if (!any_gpu_cap) {
                gpu_limit_summary = FmtDouble(*gpu.enforced_limit_w, 0) + "W / " +
                                    FmtDouble(*gpu.default_limit_w, 0) + "W";
                report.findings.push_back({
                    Severity::Ok,
                    "NVIDIA GPU",
                    gpu.name + ": Power limit healthy",
                    obs + (gpu.power_draw_w.has_value() ? (" (draw " + FmtDouble(*gpu.power_draw_w, 1) + " W)") : ""),
                    exp,
                    "Enforced GPU power limit matches or exceeds 90% of default.",
                    "No action needed."
                });
            }
        }

        if (gpu.throttle_reasons & (kNvmlThrottleSwThermalSlowdown | kNvmlThrottleHwThermalSlowdown)) {
            report.findings.push_back({
                Severity::Warning,
                "NVIDIA GPU",
                gpu.name + ": Thermal slowdown active",
                reasons_str + (gpu.temp_c.has_value() ? (" (" + std::to_string(*gpu.temp_c) + " C)") : ""),
                "No thermal slowdown",
                "The GPU driver reports thermal throttling (temperature protection, not a manufacturer quiet power preset).",
                "Improve laptop ventilation, elevate the rear, or clean fans/vents."
            });
        } else if ((gpu.throttle_reasons & kNvmlThrottleSwPowerCap) && !any_gpu_cap) {
            report.findings.push_back({
                Severity::Info,
                "NVIDIA GPU",
                gpu.name + ": At software power cap (SwPowerCap)",
                reasons_str,
                "Normal under GPU load",
                "SwPowerCap indicates the GPU is hitting its currently configured power envelope (normal during gaming unless enforced wattage is lowered).",
                "Compare enforced watts against default watts above."
            });
        }
    }

    // ------------------------------------------------------------------
    // 6. Lenovo OEM Layer (Legion, LOQ, ThinkPad, ThinkBook, IdeaPad/Yoga)
    // ------------------------------------------------------------------
    const auto& ln = report.lenovo;
    const LenovoFamily lf = (id.lenovo_family != LenovoFamily::Unknown)
                                ? id.lenovo_family
                                : (id.brand == OemBrand::Lenovo
                                       ? DetectLenovoFamily(id.model, id.system_family)
                                       : LenovoFamily::Unknown);
    const std::string family_prefix = (lf == LenovoFamily::ThinkPad)    ? "ThinkPad" :
                                      (lf == LenovoFamily::ThinkBook)   ? "ThinkBook" :
                                      (lf == LenovoFamily::Legion)      ? "Legion" :
                                      (lf == LenovoFamily::LOQ)         ? "LOQ" :
                                      (lf == LenovoFamily::IdeaPadYoga) ? "Lenovo" :
                                                                          "Lenovo";

    if (ln.access_denied) {
        report.needs_admin_hint = true;
        report.findings.push_back({
            Severity::Warning,
            "Lenovo WMI",
            "Elevation required for Lenovo firmware WMI",
            "Access Denied",
            "Administrator access",
            "Windows denied read access to Lenovo WMI classes (LENOVO_GAMEZONE_DATA / LENOVO_OTHER_METHOD / Lenovo_BiosSetting) when running unelevated.",
            "Click 'Relaunch as Admin' to inspect Lenovo firmware thermal modes, ThinkPad/ThinkBook BIOS settings, and PL1/PL2/cTGP limits."
        });
    }

    if (ln.gamezone_available || ln.other_method_available || ln.v1_method_available ||
        !ln.bios_settings.empty() || ln.lits_key_present || ln.lits_psc_current_setting.has_value()) {
        has_oem_probe = true;
    }

    if (ln.gamezone_available) {
        std::string smart_name = ln.smart_fan_mode_raw.has_value()
                                     ? DecodeLenovoSmartFanModeForFamily(*ln.smart_fan_mode_raw, lf)
                                     : "Unknown";
        if (ln.smart_fan_mode_raw.has_value()) {
            oem_profile = family_prefix + " " + smart_name;
            if (*ln.smart_fan_mode_raw == 1) {
                any_critical_oem = true;
                report.findings.push_back({
                    Severity::Critical,
                    "Lenovo Mode",
                    family_prefix + " thermal mode set to " + smart_name,
                    smart_name + " (raw 1)",
                    (lf == LenovoFamily::ThinkBook)
                        ? "Intelligent Cooling (2) or Extreme Performance (3)"
                        : "Balance (2) or Performance (3)",
                    "Quiet / Battery Saving mode explicitly lowers CPU PL1/PL2/PPT and GPU TGP power limits to keep fan noise and skin temperature down.",
                    (lf == LenovoFamily::ThinkBook)
                        ? "Press Fn+Q or switch to Intelligent Cooling / Extreme Performance in Lenovo Vantage."
                        : "Press Fn+Q (power LED turns white/red) or switch to Balance/Performance in Lenovo Vantage / Lenovo Legion Toolkit."
                });
            } else if (*ln.smart_fan_mode_raw == 2) {
                has_oem_balanced = true;
                report.findings.push_back({
                    Severity::Info,
                    "Lenovo Mode",
                    family_prefix + " thermal mode set to " + smart_name,
                    smart_name + " (raw 2)",
                    (lf == LenovoFamily::ThinkBook)
                        ? "Extreme Performance (3) for max power"
                        : "Performance (3) for max power",
                    "Balanced / Intelligent Cooling mode is active. This is a normal everyday profile, though Performance/Extreme mode raises CPU & GPU power limits higher.",
                    (lf == LenovoFamily::ThinkBook)
                        ? "Press Fn+Q or select Extreme Performance in Lenovo Vantage when you need maximum wattage."
                        : "Press Fn+Q (red LED) or select Performance in Lenovo Vantage / Legion Toolkit when you need maximum wattage."
                });
            } else {
                report.findings.push_back({
                    Severity::Ok,
                    "Lenovo Mode",
                    family_prefix + " thermal mode",
                    smart_name + " (raw " + std::to_string(*ln.smart_fan_mode_raw) + ")",
                    "Performance / Extreme / Custom",
                    "High-performance Lenovo firmware profile is active.",
                    "No action needed."
                });
            }
        }

        if (ln.real_thermal_mode_raw.has_value()) {
            std::string real_name = DecodeLenovoSmartFanModeForFamily(*ln.real_thermal_mode_raw, lf);
            if (*ln.real_thermal_mode_raw == 1 &&
                (!ln.smart_fan_mode_raw.has_value() || *ln.smart_fan_mode_raw != 1)) {
                any_critical_oem = true;
                oem_profile += " (real: Quiet!)";
                report.findings.push_back({
                    Severity::Critical,
                    "Lenovo Mode",
                    "Real EC thermal mode stuck in Quiet / Battery Saving",
                    "Real=" + real_name + " (1), Requested=" + smart_name,
                    "Matching thermal mode",
                    "LENOVO_GAMEZONE_DATA.GetThermalMode reports Quiet (1) even though Smart Fan mode requests a higher profile. This happens when the charger is insufficient, on battery, or after an EC/sleep firmware glitch.",
                    "Ensure the original AC adapter is connected, toggle Fn+Q across modes, or perform a full shutdown and 30s power-button EC drain if it stays stuck."
                });
            } else if (ln.smart_fan_mode_raw.has_value() &&
                       *ln.real_thermal_mode_raw != *ln.smart_fan_mode_raw) {
                report.findings.push_back({
                    Severity::Info,
                    "Lenovo Mode",
                    "Real thermal mode differs from Smart Fan mode",
                    "Real=" + real_name + " (" + std::to_string(*ln.real_thermal_mode_raw) +
                        "), SmartFan=" + smart_name + " (" + std::to_string(*ln.smart_fan_mode_raw) + ")",
                    "Matching mode",
                    "The EC real thermal mode differs from the Smart Fan selector value (often seen in Custom/Extreme or Auto sub-modes).",
                    "Compare actual CPU/GPU watt limits below to verify whether limits are reduced."
                });
            }
        }

        if (ln.ac_fit_for_oc.has_value()) {
            if (*ln.ac_fit_for_oc == 0 && wp.ac_online.value_or(true)) {
                any_critical_oem = true;
                power_source = "Low-Wattage AC (EC Flag)";
                report.findings.push_back({
                    Severity::Critical,
                    "Lenovo Power",
                    "Adapter flagged NOT fit for full power / OC",
                    "IsACFitForOC = 0",
                    "IsACFitForOC = 1",
                    "Lenovo's embedded controller reports the attached power adapter cannot supply full power (e.g. lower-wattage USB-C PD charger or undersized brick). Firmware locks CPU/GPU into reduced power limits.",
                    "Switch to the original full-wattage Lenovo AC adapter rated for this laptop."
                });
            } else if (*ln.ac_fit_for_oc == 1) {
                report.findings.push_back({
                    Severity::Ok,
                    "Lenovo Power",
                    "AC adapter approved for full power / OC",
                    "IsACFitForOC = 1",
                    "1",
                    "Lenovo EC confirms the connected adapter supports full-wattage operation.",
                    "No action needed."
                });
            }
        }

        if (ln.power_charge_mode.has_value() && wp.ac_online.value_or(true)) {
            if (*ln.power_charge_mode != 1) {
                any_critical_oem = true;
                if (power_source.find("Low-Wattage") == std::string::npos) {
                    power_source = "AC Non-Normal Charge (raw " + std::to_string(*ln.power_charge_mode) + ")";
                }
                report.findings.push_back({
                    Severity::Critical,
                    "Lenovo Power",
                    "EC reports abnormal / low-wattage charge mode",
                    "GetPowerChargeMode = " + std::to_string(*ln.power_charge_mode),
                    "1 (Normal AC)",
                    "Lenovo's GetPowerChargeMode returned a value other than 1 (Normal), matching low-wattage or restricted charging states that cap system performance.",
                    "Check adapter wattage, cable, and charging port; reconnect the original Lenovo charger."
                });
            }
        }

        if (ln.igpu_mode_raw.has_value() && *ln.igpu_mode_raw == 2) {
            report.findings.push_back({
                Severity::Info,
                "Lenovo GPU",
                "iGPU-Only mode active (dGPU disabled)",
                DecodeLenovoIgpuMode(*ln.igpu_mode_raw),
                "Hybrid / dGPU mode for gaming",
                "Lenovo iGPU mode 2 powers off the discrete GPU to save battery.",
                "Switch back to Hybrid or dGPU mode in Lenovo Vantage / Legion Toolkit if you need the discrete GPU."
            });
        }

        if (ln.cpu_temp_c.has_value() && *ln.cpu_temp_c >= 90) {
            report.findings.push_back({
                Severity::Warning,
                "Lenovo Thermal",
                "Elevated OEM CPU temperature reading",
                std::to_string(*ln.cpu_temp_c) + " C",
                "< 90 C",
                "Lenovo GameZone reports CPU temperature >= 90 C.",
                "Check airflow and fan cleanliness."
            });
        }
    }

    // ThinkPad / ThinkBook Lenovo Intelligent Thermal Solution (LITSSVC) registry state
    if (ln.lits_psc_current_setting.has_value()) {
        const uint32_t psc = *ln.lits_psc_current_setting;
        const std::string psc_name = DecodeLenovoLitsPscSetting(psc);
        if (oem_profile == "Not detected") {
            oem_profile = family_prefix + " LITS: " + psc_name;
        }
        if (psc == 0 && ln.services_running.lits_svc) {
            any_critical_oem = true;
            report.findings.push_back({
                Severity::Critical,
                "Lenovo LITS",
                "LITSSVC thermal policy unset / stuck (known Win11 24H2 throttling bug)",
                "CurrentSetting = 0 (" + psc_name + ")",
                "5 (Balanced) or 7 (High Performance)",
                "LITSSVC\\IC\\PSC\\CurrentSetting is 0 while LITSSVC is running. On ThinkPad and ThinkBook Intel laptops (especially Win11 24H2 with GPO/Intune power plan overrides), this drops the CPU into a severe ~10W / 500-700 MHz LP1 throttle.",
                "Remove any GPO/Intune 'Active Power Plan' override, select the default Windows Balanced plan in Control Panel, then pick Balanced or Best performance in Windows Settings > System > Power & battery."
            });
        } else if (psc == 2 || psc == 3) {
            any_critical_oem = true;
            report.findings.push_back({
                Severity::Critical,
                "Lenovo LITS",
                family_prefix + " Intelligent Thermal Solution in low-power mode",
                "CurrentSetting = " + std::to_string(psc) + " (" + psc_name + ")",
                "5 (Balanced) or 7 (High Performance)",
                "Lenovo Intelligent Thermal Solution (LITSSVC) is enforcing a reduced power ceiling (Energy Savings / Power Saver, typically ~15-20W on ThinkPad/ThinkBook instead of full 35-45W+).",
                (lf == LenovoFamily::ThinkPad)
                    ? "Open Windows Settings > System > Power & battery > Power mode and select Balanced or Best performance (press Fn+T to toggle ThinkPad Intelligent Cooling auto mode)."
                    : "Open Windows Settings > System > Power & battery > Power mode and select Balanced or Best performance, or press Fn+Q / check Lenovo Vantage."
            });
        } else if (psc == 5) {
            has_oem_balanced = true;
            report.findings.push_back({
                Severity::Info,
                "Lenovo LITS",
                family_prefix + " Intelligent Thermal Solution in Balanced mode",
                "CurrentSetting = 5 (Balanced)",
                "7 (High / Best Performance) for max wattage",
                "LITSSVC is operating in Balanced mode. On ThinkPad and ThinkBook systems, Best Performance (7) raises sustained CPU/GPU power targets (and avoids LITSSVC SPL capping on ThinkPad workstations with NVIDIA GPUs).",
                "Select 'Best performance' in Windows Settings > System > Power & battery > Power mode when maximum performance is needed."
            });
        } else if (psc == 7) {
            report.findings.push_back({
                Severity::Ok,
                "Lenovo LITS",
                family_prefix + " Intelligent Thermal Solution in High Performance",
                "CurrentSetting = 7 (High / Best Performance)",
                "7 (High Performance)",
                "LITSSVC reports full-performance Intelligent Cooling coupling.",
                "No action needed."
            });
        } else {
            report.findings.push_back({
                Severity::Info,
                "Lenovo LITS",
                "LITSSVC CurrentSetting",
                "CurrentSetting = " + std::to_string(psc) + " (" + psc_name + ")",
                "5 (Balanced) or 7 (High Performance)",
                "Captured from HKLM\\SYSTEM\\CurrentControlSet\\Services\\LITSSVC\\IC\\PSC\\CurrentSetting.",
                "Verify Windows Power Mode in Settings > System > Power & battery."
            });
        }
    }

    // Detect ThinkPad / ThinkBook LITSSVC + non-Balanced base Windows power plan conflict
    if (ln.services_running.lits_svc &&
        !wp.active_plan_guid.empty() &&
        NormalizeGuid(wp.active_plan_guid) != "381b4222-f694-41f0-9685-ff5bb260df2e" &&
        (!ln.lits_psc_current_setting.has_value() || *ln.lits_psc_current_setting != 7)) {
        report.findings.push_back({
            Severity::Warning,
            "Lenovo LITS",
            "LITSSVC running with non-default Windows Power Plan (overlay decoupling risk)",
            "Plan: " + (wp.active_plan_name.empty() ? wp.active_plan_guid : wp.active_plan_name),
            "Balanced base plan (381b4222-...) + Power Mode slider",
            "Lenovo Intelligent Thermal Solution (LITSSVC) relies on the Windows Settings Power Mode overlay, which only applies on the default Balanced power plan. Forcing a custom/High Performance plan via GPO/Intune can prevent LITSSVC from raising firmware power limits.",
            "Switch Control Panel > Power Options back to Balanced, then choose 'Best performance' in Windows Settings > System > Power & battery."
        });
    }

    if (ln.lits_msc_flag.has_value()) {
        report.findings.push_back({
            Severity::Info,
            "Lenovo LITS",
            "LITSSVC Modern Standby Cooling (MSC) flag",
            "MSC = " + std::to_string(*ln.lits_msc_flag),
            "Informational",
            "On some ThinkPad models, MSC=1 in LITSSVC\\IC\\CONFIG has been associated with post-sleep or screen-off < 0.5 GHz throttling on older ITS driver versions.",
            "Keep Lenovo Intelligent Thermal Solution driver and BIOS updated if you observe stuck clocks after sleep."
        });
    }

    // Lenovo per-mode power limits
    bool any_lenovo_limit_reduced = false;
    std::string lenovo_cpu_note;
    std::string smart_mode_name = ln.smart_fan_mode_raw.has_value()
                                      ? DecodeLenovoSmartFanModeForFamily(*ln.smart_fan_mode_raw, lf)
                                      : "Unknown";
    CheckLenovoLimit(report.findings, "CPU PL1 / SPL (Sustained)", "W", ln.cpu_pl1_spl, smart_mode_name, any_lenovo_limit_reduced, lenovo_cpu_note, false);
    CheckLenovoLimit(report.findings, "CPU PL2 / sPPT (Short-Term)", "W", ln.cpu_pl2_sppt, smart_mode_name, any_lenovo_limit_reduced, lenovo_cpu_note, false);
    CheckLenovoLimit(report.findings, "CPU fPPT / Peak Power", "W", ln.cpu_fppt, smart_mode_name, any_lenovo_limit_reduced, lenovo_cpu_note, false);
    CheckLenovoLimit(report.findings, "CPU Cross-Load Limit", "W", ln.cpu_cross_load, smart_mode_name, any_lenovo_limit_reduced, lenovo_cpu_note, false);
    CheckLenovoLimit(report.findings, "CPU Temp Target", "C", ln.cpu_temp_limit, smart_mode_name, any_lenovo_limit_reduced, lenovo_cpu_note, false);
    std::string lenovo_gpu_note;
    CheckLenovoLimit(report.findings, "GPU cTGP Limit", "W", ln.gpu_ctgp, smart_mode_name, any_lenovo_limit_reduced, lenovo_gpu_note, true);
    CheckLenovoLimit(report.findings, "GPU PPAB / Dynamic Boost", "W", ln.gpu_ppab_boost, smart_mode_name, any_lenovo_limit_reduced, lenovo_gpu_note, true);
    CheckLenovoLimit(report.findings, "GPU Temp Target", "C", ln.gpu_temp_limit, smart_mode_name, any_lenovo_limit_reduced, lenovo_gpu_note, true);

    if (any_lenovo_limit_reduced) {
        any_critical_oem = true;
    }
    if (!lenovo_cpu_note.empty() && cpu_limit_summary == "No cap detected") {
        cpu_limit_summary = "PL1 " + lenovo_cpu_note;
    }
    if (!lenovo_gpu_note.empty() && !any_gpu_found) {
        gpu_limit_summary = "cTGP " + lenovo_gpu_note;
    }

    // Lenovo ThinkPad & ThinkBook BIOS settings
    bool bios_limited = false;
    bool bios_balanced = false;
    for (const auto& kv : ln.bios_settings) {
        if (IsLenovoBiosSettingPowerLimiting(kv.first, kv.second)) {
            bios_limited = true;
            any_critical_oem = true;
            if (oem_profile == "Not detected") {
                oem_profile = family_prefix + " BIOS: " + kv.second;
            }
            const std::string bios_hint =
                (lf == LenovoFamily::ThinkBook)
                    ? ("Reboot into BIOS Setup (F2 on ThinkBook) > Configuration > System Performance Mode / Power and change '" + kv.first + "' to Extreme Performance / Intelligent Cooling (or enable Turbo/Multi-core).")
                    : ("Reboot into BIOS Setup (F1 on ThinkPad) > Config > Power and change '" + kv.first + "' to Maximize Performance (or enable Turbo Boost / Multi-Processing).");
            report.findings.push_back({
                Severity::Critical,
                "Lenovo BIOS",
                "BIOS setting limits AC performance: " + kv.first,
                kv.second,
                "MaximizePerformance / ExtremePerformance / Enabled",
                "Lenovo_BiosSetting reports an AC power/thermal or CPU setting tuned below maximum performance at the firmware level.",
                bios_hint
            });
        } else if (IsLenovoBiosSettingBalanced(kv.first, kv.second)) {
            bios_balanced = true;
            has_oem_balanced = true;
            if (oem_profile == "Not detected") {
                oem_profile = family_prefix + " BIOS: " + kv.second;
            }
            report.findings.push_back({
                Severity::Info,
                "Lenovo BIOS",
                "BIOS performance mode set to Balanced / Intelligent Cooling: " + kv.first,
                kv.second,
                "Extreme Performance for max wattage",
                "Firmware is configured for Balanced / Intelligent Cooling rather than Battery Saving. Higher sustained CPU wattage is available in Extreme Performance mode.",
                (lf == LenovoFamily::ThinkBook)
                    ? "Press Fn+Q, open Lenovo Vantage, or change '" + kv.first + "' in BIOS Setup (F2) to Extreme Performance."
                    : "Switch to Best Performance in Windows Power Mode / Commercial Vantage or BIOS Setup (F1)."
            });
        } else if (IsLenovoBiosSettingPowerRelated(kv.first)) {
            report.findings.push_back({
                Severity::Info,
                "Lenovo BIOS",
                "BIOS power setting: " + kv.first,
                kv.second,
                "Informational",
                "Captured from root\\WMI Lenovo_BiosSetting.",
                "No change required unless troubleshooting."
            });
        }
    }
    if (!bios_limited && !bios_balanced && oem_profile == "Not detected" && !ln.bios_settings.empty()) {
        oem_profile = family_prefix + " (BIOS OK)";
    }

    if (id.brand == OemBrand::Lenovo) {
        std::vector<std::string> svcs;
        if (ln.services_running.lits_svc) svcs.push_back("LITSSVC");
        if (ln.services_running.vantage_svc) svcs.push_back("Vantage");
        if (ln.services_running.imcontroller_svc) svcs.push_back("ImController");
        if (ln.services_running.pm_svc) svcs.push_back("LenovoPM");
        if (ln.services_running.intel_ipf_svc) svcs.push_back("Intel IPF");
        if (ln.services_running.intel_dptf_svc) svcs.push_back("Intel DPTF");
        if (ln.energy_drv_present) svcs.push_back("EnergyDrv");
        report.findings.push_back({
            Severity::Info,
            "Lenovo Stack",
            family_prefix + " thermal/power services & drivers",
            svcs.empty() ? "None detected running" : JoinStrings(svcs, ", "),
            "Informational",
            "Background OEM power services (LITSSVC, Vantage, LenovoPM, Intel IPF/DPTF, EnergyDrv) dynamically adjust power limits based on skin temperature, lap detection, and Windows power mode.",
            (lf == LenovoFamily::ThinkPad)
                ? "On ThinkPad, press Fn+T to toggle Intelligent Cooling auto mode and use Windows Power Mode (Best performance) or Commercial Vantage."
                : "If power limits drop unexpectedly while cool, review Lenovo Vantage Intelligent Cooling / Fn+Q mode settings."
        });
    }

    // ------------------------------------------------------------------
    // 7. ASUS OEM Layer
    // ------------------------------------------------------------------
    const auto& ax = report.asus;
    if (ax.access_denied) {
        report.needs_admin_hint = true;
        report.findings.push_back({
            Severity::Warning,
            "ASUS ATKACPI",
            "Elevation required for ASUS ATKACPI / WMI",
            "Access Denied",
            "Administrator access",
            "Access to \\\\.\\ATKACPI or root\\WMI AsusAtkWmi_WMNB was denied without administrator privileges.",
            "Click 'Relaunch as Admin' to read ASUS firmware performance modes, charger state, and PPT limits."
        });
    }

    if (ax.atkacpi_connected || ax.wmi_fallback_used) {
        has_oem_probe = true;
        if (ax.rog_perf_mode_raw.has_value()) {
            std::string m = DecodeAsusRogMode(*ax.rog_perf_mode_raw);
            oem_profile = "ASUS " + m;
            if (*ax.rog_perf_mode_raw == 2) {
                any_critical_oem = true;
                report.findings.push_back({
                    Severity::Critical,
                    "ASUS Mode",
                    "ASUS ROG/TUF performance mode set to Silent",
                    "Silent (0x00120075 = 2)",
                    "Performance/Balanced (0) or Turbo (1)",
                    "ASUS Silent mode lowers factory CPU SPL/sPPT/fPPT limits and GPU TGP/Dynamic Boost ceilings to reduce fan acoustics.",
                    "Press Fn+F5 (or the ROG fan hotkey) or switch to Performance/Turbo in Armoury Crate or G-Helper."
                });
            } else if (*ax.rog_perf_mode_raw == 0) {
                has_oem_balanced = true;
                report.findings.push_back({
                    Severity::Info,
                    "ASUS Mode",
                    "ASUS ROG/TUF mode set to Balanced",
                    "Balanced (0x00120075 = 0)",
                    "Turbo (1) for max power",
                    "Balanced / Performance mode is active. Turbo (1) unlocks higher firmware power limits and fan speeds on AC.",
                    "Switch to Turbo in Armoury Crate or G-Helper when maximum CPU/GPU wattage is needed."
                });
            } else {
                report.findings.push_back({
                    Severity::Ok,
                    "ASUS Mode",
                    "ASUS ROG/TUF performance mode",
                    m + " (0x00120075 = " + std::to_string(*ax.rog_perf_mode_raw) + ")",
                    "Turbo / Full Speed / Manual",
                    "High-performance ASUS firmware preset is active.",
                    "No action needed."
                });
            }
        } else if (ax.vivo_perf_mode_raw.has_value()) {
            // NOTE: VivoBook/ZenBook endpoint 0x00110019 swaps Silent (1) and Performance (2) vs ROG!
            std::string m = DecodeAsusVivoMode(*ax.vivo_perf_mode_raw);
            oem_profile = "ASUS " + m;
            if (*ax.vivo_perf_mode_raw == 1) {
                any_critical_oem = true;
                report.findings.push_back({
                    Severity::Critical,
                    "ASUS Mode",
                    "ASUS VivoBook/ZenBook fan profile set to Whisper / Silent",
                    "Whisper/Silent (0x00110019 = 1)",
                    "Standard (0) or Performance (2)",
                    "Whisper/Silent mode reduces firmware CPU power limits to keep noise down. Note: on VivoBook/ZenBook 0x00110019, value 1 is Silent (opposite of ROG).",
                    "Press Fn+F or switch Fan Profile to Standard / Performance in MyASUS or G-Helper."
                });
            } else if (*ax.vivo_perf_mode_raw == 0) {
                has_oem_balanced = true;
                report.findings.push_back({
                    Severity::Info,
                    "ASUS Mode",
                    "ASUS VivoBook/ZenBook fan profile set to Standard",
                    "Standard (0x00110019 = 0)",
                    "Performance (2) / Full Speed (3)",
                    "Standard/Balanced fan profile is active. Performance mode increases sustained power limits.",
                    "Switch to Performance in MyASUS or G-Helper when you need peak sustained performance."
                });
            } else {
                report.findings.push_back({
                    Severity::Ok,
                    "ASUS Mode",
                    "ASUS VivoBook/ZenBook fan profile",
                    m + " (0x00110019 = " + std::to_string(*ax.vivo_perf_mode_raw) + ")",
                    "Performance / Full Speed",
                    "High-performance ASUS consumer firmware profile is active.",
                    "No action needed."
                });
            }
        }

        if (ax.charger_mode_raw.has_value() && wp.ac_online.value_or(true)) {
            if (IsAsusUsbcOnlyCharger(*ax.charger_mode_raw)) {
                any_critical_oem = true;
                power_source = "USB-C PD Only (Reduced)";
                report.findings.push_back({
                    Severity::Critical,
                    "ASUS Power",
                    "USB-C PD-only charger detected (no barrel AC)",
                    "ChargerMode 0x0012006C = " + std::to_string(*ax.charger_mode_raw),
                    "Barrel AC bit set (val & 1 != 0)",
                    "ASUS gaming and creator laptops enforce lower CPU/GPU power limits and disable Turbo mode when powered solely by USB-C Power Delivery instead of the dedicated barrel adapter.",
                    "Connect the original ASUS barrel power brick for full CPU/GPU wattage and Turbo mode."
                });
            } else if (*ax.charger_mode_raw > 0) {
                report.findings.push_back({
                    Severity::Ok,
                    "ASUS Power",
                    "ASUS barrel AC adapter detected",
                    "ChargerMode 0x0012006C = " + std::to_string(*ax.charger_mode_raw),
                    "Barrel AC present",
                    "Full barrel AC power input is detected by ATKACPI.",
                    "No action needed."
                });
            }
        }

        if (ax.power_saving_raw.has_value() && *ax.power_saving_raw == 1) {
            any_critical_oem = true;
            report.findings.push_back({
                Severity::Critical,
                "ASUS Mode",
                "ASUS Power Saving Mode active",
                "0x00090032 = 1",
                "0 (Off)",
                "ASUS firmware Power Saving Mode is enabled, throttling platform power limits.",
                "Disable Power Saving Mode in Armoury Crate / MyASUS / G-Helper."
            });
        }

        if (ax.gpu_eco_raw.has_value() && *ax.gpu_eco_raw == 1) {
            report.findings.push_back({
                Severity::Info,
                "ASUS GPU",
                "ASUS GPU Eco Mode enabled (dGPU powered off)",
                "GPUEco = 1",
                "0 (Standard / Ultimate) for dGPU",
                "Eco mode turns off the discrete GPU completely to maximize battery life.",
                "Switch GPU mode to Standard or Ultimate in Armoury Crate / G-Helper if you want discrete GPU performance."
            });
        }

        if ((ax.max_p_cores.has_value() && ax.active_p_cores.has_value() &&
             *ax.max_p_cores > 0 && *ax.active_p_cores >= 0 && *ax.active_p_cores < *ax.max_p_cores) ||
            (ax.max_e_cores.has_value() && ax.active_e_cores.has_value() &&
             *ax.max_e_cores > 0 && *ax.active_e_cores >= 0 && *ax.active_e_cores < *ax.max_e_cores)) {
            any_critical_oem = true;
            std::string obs = std::to_string(ax.active_p_cores.value_or(-1)) + "P+" +
                              std::to_string(ax.active_e_cores.value_or(-1)) + "E";
            std::string exp = std::to_string(ax.max_p_cores.value_or(-1)) + "P+" +
                              std::to_string(ax.max_e_cores.value_or(-1)) + "E";
            cpu_limit_summary = "Cores " + obs + " / " + exp;
            report.findings.push_back({
                Severity::Critical,
                "ASUS CPU",
                "CPU cores disabled by firmware",
                obs,
                exp,
                "ATKACPI reports fewer active P/E cores than the maximum hardware configuration (0x001200D2 vs 0x001200D3).",
                "Restore full core configuration in Armoury Crate / G-Helper or BIOS and reboot."
            });
        }

        // Report readable ASUS PPT/TGP telemetry
        std::vector<std::string> ppt_parts;
        if (ax.ppt_spl_w.has_value())      ppt_parts.push_back("SPL " + std::to_string(*ax.ppt_spl_w) + "W");
        if (ax.ppt_sppt_w.has_value())     ppt_parts.push_back("sPPT " + std::to_string(*ax.ppt_sppt_w) + "W");
        if (ax.ppt_fppt_w.has_value())     ppt_parts.push_back("fPPT " + std::to_string(*ax.ppt_fppt_w) + "W");
        if (ax.ppt_cpu_b0_w.has_value())   ppt_parts.push_back("CPU " + std::to_string(*ax.ppt_cpu_b0_w) + "W");
        if (ax.ppt_total_b1_w.has_value()) ppt_parts.push_back("Total " + std::to_string(*ax.ppt_total_b1_w) + "W");
        if (!ppt_parts.empty()) {
            if (cpu_limit_summary == "No cap detected") cpu_limit_summary = ppt_parts.front();
            report.findings.push_back({
                Severity::Info,
                "ASUS Telemetry",
                "ATKACPI PPT readings (write-only on many models)",
                JoinStrings(ppt_parts, ", "),
                "Reference only",
                "Some ASUS BIOS versions return status flags or cached values rather than live watts on PPT DSTS reads.",
                "Use the 6s Load Probe to verify real sustained CPU clock behavior."
            });
        }

        std::vector<std::string> gpu_parts;
        if (ax.gpu_base_w.has_value())  gpu_parts.push_back("Base " + std::to_string(*ax.gpu_base_w) + "W");
        if (ax.gpu_add_w.has_value())   gpu_parts.push_back("+" + std::to_string(*ax.gpu_add_w) + "W cTGP");
        if (ax.gpu_boost_w.has_value()) gpu_parts.push_back("+" + std::to_string(*ax.gpu_boost_w) + "W Boost");
        if (!gpu_parts.empty()) {
            if (!any_gpu_found && gpu_limit_summary == "No discrete GPU / OK") {
                gpu_limit_summary = gpu_parts.front();
            }
            report.findings.push_back({
                Severity::Info,
                "ASUS GPU",
                "ATKACPI GPU power readings",
                JoinStrings(gpu_parts, ", "),
                "Reference only",
                "Values read from ASUS ATKACPI endpoints 0x00120099 / 0x00120098 / 0x001200C0.",
                "Cross-check against NVIDIA NVML enforced wattage if present."
            });
        }

        std::vector<std::string> therm_parts;
        if (ax.cpu_temp_c.has_value())  therm_parts.push_back("CPU " + std::to_string(*ax.cpu_temp_c) + " C");
        if (ax.gpu_temp_c.has_value())  therm_parts.push_back("GPU " + std::to_string(*ax.gpu_temp_c) + " C");
        if (ax.cpu_fan_rpm.has_value()) therm_parts.push_back("CPU Fan " + std::to_string(*ax.cpu_fan_rpm * 100) + " RPM");
        if (ax.gpu_fan_rpm.has_value()) therm_parts.push_back("GPU Fan " + std::to_string(*ax.gpu_fan_rpm * 100) + " RPM");
        if (!therm_parts.empty()) {
            report.findings.push_back({
                Severity::Info,
                "ASUS Telemetry",
                "ASUS EC temperatures & fans",
                JoinStrings(therm_parts, ", "),
                "Informational",
                "Live readings from ATKACPI thermal/fan endpoints (fan values are typically in 100 RPM units).",
                "No action needed."
            });
        }
    }

    if (id.brand == OemBrand::Asus) {
        std::vector<std::string> svcs;
        if (ax.services_running.armoury_crate_svc) svcs.push_back("ArmouryCrate");
        if (ax.services_running.asus_optimization_svc) svcs.push_back("AsusOptimization");
        if (ax.services_running.asus_system_analysis_svc) svcs.push_back("AsusSystemAnalysis");
        if (ax.services_running.intel_ipf_svc) svcs.push_back("Intel IPF");
        if (ax.services_running.intel_dptf_svc) svcs.push_back("Intel DPTF");
        report.findings.push_back({
            Severity::Info,
            "ASUS Stack",
            "OEM thermal/power services",
            svcs.empty() ? "None detected running" : JoinStrings(svcs, ", "),
            "Informational",
            "Running Armoury Crate alongside G-Helper can cause competing writes to ASUS power mode registers.",
            "Use only one ASUS control utility at a time."
        });
    }

    // ------------------------------------------------------------------
    // 8. Controlled 6s Load Probe Result
    // ------------------------------------------------------------------
    if (report.load_probe.ran) {
        const auto& lp = report.load_probe;
        std::ostringstream obs;
        obs << "Burst " << FmtDouble(lp.burst_avg_mhz, 0) << " MHz -> Sust "
            << FmtDouble(lp.sustained_avg_mhz, 0) << " MHz";
        if (lp.base_mhz > 0) obs << " (base " << FmtDouble(lp.base_mhz, 0) << " MHz)";
        if (lp.min_perf_limit_pct.has_value()) obs << ", min limit " << FmtDouble(*lp.min_perf_limit_pct, 0) << "%";
        if (lp.max_temp_c.has_value()) obs << ", max " << FmtDouble(*lp.max_temp_c, 0) << " C";

        switch (lp.classification) {
            case LoadClassification::OemPowerOrFirmwareCap:
                any_critical_oem = true;
                cpu_limit_summary = "Load: " + FmtDouble(lp.sustained_avg_mhz, 0) + " MHz capped";
                report.findings.push_back({
                    Severity::Critical,
                    "Load Probe",
                    "CPU held back by OEM/firmware power cap under load",
                    obs.str(),
                    "Sustained >= 75% base, 100% limit",
                    "During the controlled CPU load burst, performance was capped while temperatures stayed below 85 C (or no thermal limit triggered). This strongly indicates a firmware/OEM power cap, Silent mode, or low-wattage adapter.",
                    "Switch to Performance/Turbo mode and check AC adapter wattage."
                });
                break;
            case LoadClassification::ThermalThrottling:
                report.findings.push_back({
                    Severity::Warning,
                    "Load Probe",
                    "CPU/GPU hit thermal throttling under load",
                    obs.str(),
                    "Peak temp < 90 C, no passive limit",
                    "Clocks dropped alongside high temperature (>= 90 C) or ACPI/NVML thermal throttling flags — this is cooling-limited rather than a quiet manufacturer power cap.",
                    "Clean vents/fans, check fan curve mode, or improve chassis airflow."
                });
                break;
            case LoadClassification::SustainedPowerDroop:
                report.findings.push_back({
                    Severity::Warning,
                    "Load Probe",
                    "Sustained power droop (PL2 -> PL1 transition) while cool",
                    obs.str(),
                    "Sustained near/above base clock",
                    "The CPU boosted strongly above base clock initially, then settled back between 75% and 99% of base while remaining cool (< 85 C). Typical of conservative PL1/SPL sustained power limits.",
                    "Select Performance/Turbo mode if you want higher sustained PL1/SPL wattage."
                });
                break;
            case LoadClassification::HealthyFullSpeed:
                report.findings.push_back({
                    Severity::Ok,
                    "Load Probe",
                    "Load probe sustained healthy clocks",
                    obs.str(),
                    "Sustained >= base / 100% limit",
                    "The CPU sustained expected frequency without hitting OEM firmware caps or thermal limits during the burst.",
                    "No action needed."
                });
                break;
            case LoadClassification::NotRun:
                break;
        }
    }

    // Sort findings by severity (Critical -> Warning -> Info -> Ok)
    std::stable_sort(report.findings.begin(), report.findings.end(),
                     [](const Finding& a, const Finding& b) {
                         return SeverityRank(a.severity) < SeverityRank(b.severity);
                     });

    report.oem_profile_label = oem_profile;
    report.power_source_label = power_source;
    report.cpu_limit_label = cpu_limit_summary;
    report.gpu_limit_label = gpu_limit_summary;

    // Determine final verdict
    const bool almost_no_data = !wp.query_ok && !wp.pdh_ok && !has_oem_probe && !any_gpu_found;

    if (almost_no_data) {
        report.verdict = VerdictLevel::Inconclusive;
        report.verdict_headline = "Inconclusive — insufficient telemetry available";
        report.verdict_summary = "PowerLimitCheck could not read Windows power telemetry or OEM interfaces.";
        report.top_remediation = report.needs_admin_hint
                                     ? "Click 'Relaunch as Admin' and re-run the scan."
                                     : "Verify Windows WMI/PDH services are running and retry.";
    } else if (any_critical_oem) {
        report.verdict = VerdictLevel::OemPowerLimited;
        report.verdict_headline = "Manufacturer Power Limit / Reduced Mode Detected";
        for (const auto& f : report.findings) {
            if (f.severity == Severity::Critical) {
                report.verdict_summary = f.title + " (" + f.observed + ").";
                report.top_remediation = f.remediation;
                break;
            }
        }
    } else if (any_win_or_battery) {
        report.verdict = VerdictLevel::WindowsOrBatteryLimited;
        report.verdict_headline = "Windows or Battery Power Limit Active";
        for (const auto& f : report.findings) {
            if (f.severity == Severity::Warning) {
                report.verdict_summary = f.title + " (" + f.observed + ").";
                report.top_remediation = f.remediation;
                break;
            }
        }
    } else if (has_oem_balanced) {
        report.verdict = VerdictLevel::BalancedOemMode;
        report.verdict_headline = "Balanced OEM Mode (No Forced Caps)";
        report.verdict_summary = "Running normally on AC with no forced throttling, but " + oem_profile +
                                 " uses moderate limits below Performance/Turbo.";
        if (id.brand == OemBrand::Asus) {
            report.top_remediation = "Switch to Turbo/Performance (Fn+F5 or G-Helper/Armoury Crate) for maximum wattage.";
        } else if (lf == LenovoFamily::ThinkPad) {
            report.top_remediation = "Select 'Best performance' in Windows Power Mode (and press Fn+T if Intelligent Cooling auto-mode is active) for maximum wattage.";
        } else if (lf == LenovoFamily::ThinkBook) {
            report.top_remediation = "Press Fn+Q or select Extreme Performance in Lenovo Vantage for maximum wattage.";
        } else {
            report.top_remediation = "Switch to Performance mode (Fn+Q or Vantage/Legion Toolkit) for maximum wattage.";
        }
    } else {
        report.verdict = VerdictLevel::FullPerformance;
        report.verdict_headline = "No Manufacturer Power Limit Detected";
        report.verdict_summary = "AC power, Windows policy, runtime counters, and available OEM probes look healthy.";
        report.top_remediation = report.load_probe.ran
                                     ? "System sustained healthy performance during the 6s load probe."
                                     : "Optional: run the 6s Load Probe to confirm sustained clocks under real load.";
    }
}

} // namespace plc
