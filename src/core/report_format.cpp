#include "report_format.h"

#include <cstdio>
#include <iomanip>
#include <sstream>

namespace plc {

namespace {

std::string JsonEscape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b";  break;
            case '\f': out += "\\f";  break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case '\t': out += "\\t";  break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out += static_cast<char>(c);
                }
        }
    }
    return out;
}

std::string JsonStr(const std::string& s) {
    return "\"" + JsonEscape(s) + "\"";
}

std::string JsonOptInt(const std::optional<int>& v) {
    return v.has_value() ? std::to_string(*v) : "null";
}

std::string JsonOptU32(const std::optional<uint32_t>& v) {
    return v.has_value() ? std::to_string(*v) : "null";
}

std::string JsonOptU64(const std::optional<uint64_t>& v) {
    return v.has_value() ? std::to_string(*v) : "null";
}

std::string JsonOptBool(const std::optional<bool>& v) {
    return v.has_value() ? (*v ? "true" : "false") : "null";
}

std::string JsonOptDouble(const std::optional<double>& v) {
    if (!v.has_value()) return "null";
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(2) << *v;
    return oss.str();
}

void AppendLimitJson(std::ostringstream& os, const char* key, const PowerLimitSpec& sp, bool comma) {
    os << "      " << JsonStr(key) << ": {\"cur\": " << JsonOptInt(sp.cur)
       << ", \"activeDefault\": " << JsonOptInt(sp.active_mode_default)
       << ", \"perfDefault\": " << JsonOptInt(sp.perf_mode_default)
       << ", \"max\": " << JsonOptInt(sp.max_value) << "}" << (comma ? "," : "") << "\n";
}

} // namespace

std::string FormatTextReport(const DiagnosticReport& r) {
    std::ostringstream os;
    os << "================================================================\n";
    os << "PowerLimitCheck Diagnostic Report\n";
    if (!r.timestamp_iso.empty()) os << "Timestamp : " << r.timestamp_iso << "\n";
    os << "================================================================\n\n";

    os << "VERDICT   : " << VerdictLevelToString(r.verdict) << " - " << r.verdict_headline << "\n";
    if (!r.verdict_summary.empty()) os << "SUMMARY   : " << r.verdict_summary << "\n";
    if (!r.top_remediation.empty()) os << "ACTION    : " << r.top_remediation << "\n";
    os << "\n";

    os << "--- System Identity ---\n";
    os << "Manufacturer : " << r.identity.manufacturer << " (" << OemBrandToString(r.identity.brand) << ")\n";
    os << "Model        : " << r.identity.model << "\n";
    if (!r.identity.system_family.empty()) os << "Family       : " << r.identity.system_family << "\n";
    os << "BIOS         : " << r.identity.bios_version << "\n";
    os << "CPU          : " << r.identity.cpu_name << " (" << r.identity.logical_cores << " logical cores)\n";
    os << "Privileges   : " << (r.identity.is_admin ? "Administrator" : "Standard User") << "\n\n";

    os << "--- Snapshot Summary ---\n";
    os << "OEM Profile  : " << r.oem_profile_label << "\n";
    os << "Power Source : " << r.power_source_label << "\n";
    os << "CPU Limits   : " << r.cpu_limit_label << "\n";
    os << "GPU Power    : " << r.gpu_limit_label << "\n\n";

    if (r.load_probe.ran) {
        os << "--- 6s Load Probe ---\n";
        os << "Classification : " << LoadClassificationToString(r.load_probe.classification) << "\n";
        os << "Samples        : " << r.load_probe.sample_count << " over "
           << std::fixed << std::setprecision(1) << r.load_probe.duration_sec << "s\n";
        os << "Clocks (MHz)   : base=" << std::setprecision(0) << r.load_probe.base_mhz
           << ", burst=" << r.load_probe.burst_avg_mhz
           << ", sustained=" << r.load_probe.sustained_avg_mhz << "\n";
        if (r.load_probe.min_perf_limit_pct.has_value()) {
            os << "Min Perf Limit : " << std::setprecision(0) << *r.load_probe.min_perf_limit_pct << "%\n";
        }
        if (r.load_probe.max_temp_c.has_value()) {
            os << "Max Temp       : " << std::setprecision(0) << *r.load_probe.max_temp_c << " C\n";
        }
        os << "\n";
    }

    os << "--- Detailed Findings (" << r.findings.size() << ") ---\n";
    for (const auto& f : r.findings) {
        os << "[" << SeverityToString(f.severity) << "] [" << f.category << "] " << f.title << "\n";
        os << "  Observed    : " << f.observed << "\n";
        os << "  Expected    : " << f.expected << "\n";
        os << "  Explanation : " << f.explanation << "\n";
        if (!f.remediation.empty()) {
            os << "  Remediation : " << f.remediation << "\n";
        }
        os << "\n";
    }

    return os.str();
}

std::string FormatJsonReport(const DiagnosticReport& r) {
    std::ostringstream os;
    os << "{\n";
    os << "  \"timestamp\": " << JsonStr(r.timestamp_iso) << ",\n";
    os << "  \"verdict\": " << JsonStr(VerdictLevelToString(r.verdict)) << ",\n";
    os << "  \"verdictHeadline\": " << JsonStr(r.verdict_headline) << ",\n";
    os << "  \"verdictSummary\": " << JsonStr(r.verdict_summary) << ",\n";
    os << "  \"topRemediation\": " << JsonStr(r.top_remediation) << ",\n";
    os << "  \"needsAdminHint\": " << (r.needs_admin_hint ? "true" : "false") << ",\n";
    os << "  \"cards\": {\n";
    os << "    \"oemProfile\": " << JsonStr(r.oem_profile_label) << ",\n";
    os << "    \"powerSource\": " << JsonStr(r.power_source_label) << ",\n";
    os << "    \"cpuLimits\": " << JsonStr(r.cpu_limit_label) << ",\n";
    os << "    \"gpuLimits\": " << JsonStr(r.gpu_limit_label) << "\n";
    os << "  },\n";

    os << "  \"identity\": {\n";
    os << "    \"manufacturer\": " << JsonStr(r.identity.manufacturer) << ",\n";
    os << "    \"brand\": " << JsonStr(OemBrandToString(r.identity.brand)) << ",\n";
    os << "    \"model\": " << JsonStr(r.identity.model) << ",\n";
    os << "    \"systemFamily\": " << JsonStr(r.identity.system_family) << ",\n";
    os << "    \"biosVersion\": " << JsonStr(r.identity.bios_version) << ",\n";
    os << "    \"cpuName\": " << JsonStr(r.identity.cpu_name) << ",\n";
    os << "    \"logicalCores\": " << r.identity.logical_cores << ",\n";
    os << "    \"isAdmin\": " << (r.identity.is_admin ? "true" : "false") << "\n";
    os << "  },\n";

    os << "  \"windowsPower\": {\n";
    os << "    \"queryOk\": " << (r.win_power.query_ok ? "true" : "false") << ",\n";
    os << "    \"acOnline\": " << JsonOptBool(r.win_power.ac_online) << ",\n";
    os << "    \"batteryPercent\": " << JsonOptInt(r.win_power.battery_percent) << ",\n";
    os << "    \"energySaverActive\": " << JsonOptBool(r.win_power.energy_saver_active) << ",\n";
    os << "    \"activePlanGuid\": " << JsonStr(r.win_power.active_plan_guid) << ",\n";
    os << "    \"activePlanName\": " << JsonStr(r.win_power.active_plan_name) << ",\n";
    os << "    \"effectiveOverlayGuid\": " << JsonStr(r.win_power.effective_overlay_guid) << ",\n";
    os << "    \"effectiveOverlayName\": " << JsonStr(r.win_power.effective_overlay_name) << ",\n";
    os << "    \"procThrottleMaxPct\": " << JsonOptU32(r.win_power.proc_throttle_max_pct) << ",\n";
    os << "    \"procThrottleMaxHeteroPct\": " << JsonOptU32(r.win_power.proc_throttle_max_hetero_pct) << ",\n";
    os << "    \"boostMode\": " << JsonOptU32(r.win_power.boost_mode) << ",\n";
    os << "    \"maxFreqMhz\": " << JsonOptU32(r.win_power.max_freq_mhz) << ",\n";
    os << "    \"eppValue\": " << JsonOptU32(r.win_power.epp_value) << ",\n";
    os << "    \"coolingPolicyActive\": " << JsonOptU32(r.win_power.cooling_policy_active) << ",\n";
    os << "    \"procInfoMaxMhz\": " << JsonOptU32(r.win_power.proc_info_max_mhz) << ",\n";
    os << "    \"procInfoMinMhzLimit\": " << JsonOptU32(r.win_power.proc_info_min_mhz_limit) << ",\n";
    os << "    \"procInfoMaxMhzLimit\": " << JsonOptU32(r.win_power.proc_info_max_mhz_limit) << ",\n";
    os << "    \"anyCoreMhzCapped\": " << (r.win_power.any_core_mhz_capped ? "true" : "false") << ",\n";
    os << "    \"pdhOk\": " << (r.win_power.pdh_ok ? "true" : "false") << ",\n";
    os << "    \"processorFreqMhz\": " << JsonOptDouble(r.win_power.processor_freq_mhz) << ",\n";
    os << "    \"pctProcessorPerformance\": " << JsonOptDouble(r.win_power.pct_processor_performance) << ",\n";
    os << "    \"effectiveMhz\": " << JsonOptDouble(r.win_power.effective_mhz) << ",\n";
    os << "    \"pctPerformanceLimit\": " << JsonOptDouble(r.win_power.pct_performance_limit) << ",\n";
    os << "    \"perfLimitFlags\": " << JsonOptU64(r.win_power.perf_limit_flags) << ",\n";
    os << "    \"pctProcessorUtility\": " << JsonOptDouble(r.win_power.pct_processor_utility) << ",\n";
    os << "    \"thermalZoneMinPassiveLimit\": " << JsonOptDouble(r.win_power.thermal_zone_min_passive_limit) << ",\n";
    os << "    \"thermalZoneThrottleReasons\": " << JsonOptU64(r.win_power.thermal_zone_throttle_reasons) << ",\n";
    os << "    \"thermalZoneMaxTempC\": " << JsonOptDouble(r.win_power.thermal_zone_max_temp_c) << "\n";
    os << "  },\n";

    os << "  \"eventLog\": {\n";
    os << "    \"accessOk\": " << (r.event_log.access_ok ? "true" : "false") << ",\n";
    os << "    \"totalEvent37Count\": " << r.event_log.total_event37_count << ",\n";
    os << "    \"postBootEvent37Count\": " << r.event_log.post_boot_event37_count << ",\n";
    os << "    \"maxDurationSec\": " << r.event_log.max_duration_sec << ",\n";
    os << "    \"bootCount7d\": " << r.event_log.boot_count_7d << ",\n";
    os << "    \"mostRecentTimestamp\": " << JsonStr(r.event_log.most_recent_timestamp) << "\n";
    os << "  },\n";

    os << "  \"gpus\": [\n";
    for (size_t i = 0; i < r.gpus.size(); ++i) {
        const auto& g = r.gpus[i];
        os << "    {\n";
        os << "      \"present\": " << (g.present ? "true" : "false") << ",\n";
        os << "      \"name\": " << JsonStr(g.name) << ",\n";
        os << "      \"tempC\": " << JsonOptInt(g.temp_c) << ",\n";
        os << "      \"powerDrawW\": " << JsonOptDouble(g.power_draw_w) << ",\n";
        os << "      \"defaultLimitW\": " << JsonOptDouble(g.default_limit_w) << ",\n";
        os << "      \"currentLimitW\": " << JsonOptDouble(g.current_limit_w) << ",\n";
        os << "      \"enforcedLimitW\": " << JsonOptDouble(g.enforced_limit_w) << ",\n";
        os << "      \"minLimitW\": " << JsonOptDouble(g.min_limit_w) << ",\n";
        os << "      \"maxLimitW\": " << JsonOptDouble(g.max_limit_w) << ",\n";
        os << "      \"throttleReasons\": " << g.throttle_reasons << "\n";
        os << "    }" << (i + 1 < r.gpus.size() ? "," : "") << "\n";
    }
    os << "  ],\n";

    os << "  \"lenovo\": {\n";
    os << "    \"family\": " << JsonStr(LenovoFamilyToString(r.identity.lenovo_family)) << ",\n";
    os << "    \"gamezoneAvailable\": " << (r.lenovo.gamezone_available ? "true" : "false") << ",\n";
    os << "    \"smartFanSupported\": " << (r.lenovo.smart_fan_supported ? "true" : "false") << ",\n";
    os << "    \"smartFanModeRaw\": " << JsonOptInt(r.lenovo.smart_fan_mode_raw) << ",\n";
    os << "    \"realThermalModeRaw\": " << JsonOptInt(r.lenovo.real_thermal_mode_raw) << ",\n";
    os << "    \"acFitForOc\": " << JsonOptInt(r.lenovo.ac_fit_for_oc) << ",\n";
    os << "    \"powerChargeMode\": " << JsonOptInt(r.lenovo.power_charge_mode) << ",\n";
    os << "    \"igpuModeRaw\": " << JsonOptInt(r.lenovo.igpu_mode_raw) << ",\n";
    os << "    \"cpuTempC\": " << JsonOptInt(r.lenovo.cpu_temp_c) << ",\n";
    os << "    \"gpuTempC\": " << JsonOptInt(r.lenovo.gpu_temp_c) << ",\n";
    os << "    \"otherMethodAvailable\": " << (r.lenovo.other_method_available ? "true" : "false") << ",\n";
    os << "    \"v1MethodAvailable\": " << (r.lenovo.v1_method_available ? "true" : "false") << ",\n";
    os << "    \"accessDenied\": " << (r.lenovo.access_denied ? "true" : "false") << ",\n";
    os << "    \"energyDrvPresent\": " << (r.lenovo.energy_drv_present ? "true" : "false") << ",\n";
    os << "    \"litsKeyPresent\": " << (r.lenovo.lits_key_present ? "true" : "false") << ",\n";
    os << "    \"litsPscCurrentSetting\": " << JsonOptU32(r.lenovo.lits_psc_current_setting) << ",\n";
    os << "    \"litsMscFlag\": " << JsonOptU32(r.lenovo.lits_msc_flag) << ",\n";
    os << "    \"limits\": {\n";
    AppendLimitJson(os, "cpuPl1Spl", r.lenovo.cpu_pl1_spl, true);
    AppendLimitJson(os, "cpuPl2Sppt", r.lenovo.cpu_pl2_sppt, true);
    AppendLimitJson(os, "cpuFppt", r.lenovo.cpu_fppt, true);
    AppendLimitJson(os, "cpuCrossLoad", r.lenovo.cpu_cross_load, true);
    AppendLimitJson(os, "cpuTempLimit", r.lenovo.cpu_temp_limit, true);
    AppendLimitJson(os, "gpuCtgp", r.lenovo.gpu_ctgp, true);
    AppendLimitJson(os, "gpuPpabBoost", r.lenovo.gpu_ppab_boost, true);
    AppendLimitJson(os, "gpuTempLimit", r.lenovo.gpu_temp_limit, false);
    os << "    }\n";
    os << "  },\n";

    os << "  \"asus\": {\n";
    os << "    \"atkacpiConnected\": " << (r.asus.atkacpi_connected ? "true" : "false") << ",\n";
    os << "    \"wmiFallbackUsed\": " << (r.asus.wmi_fallback_used ? "true" : "false") << ",\n";
    os << "    \"accessDenied\": " << (r.asus.access_denied ? "true" : "false") << ",\n";
    os << "    \"rogPerfModeRaw\": " << JsonOptInt(r.asus.rog_perf_mode_raw) << ",\n";
    os << "    \"vivoPerfModeRaw\": " << JsonOptInt(r.asus.vivo_perf_mode_raw) << ",\n";
    os << "    \"chargerModeRaw\": " << JsonOptInt(r.asus.charger_mode_raw) << ",\n";
    os << "    \"powerSavingRaw\": " << JsonOptInt(r.asus.power_saving_raw) << ",\n";
    os << "    \"gpuEcoRaw\": " << JsonOptInt(r.asus.gpu_eco_raw) << ",\n";
    os << "    \"pptSplW\": " << JsonOptInt(r.asus.ppt_spl_w) << ",\n";
    os << "    \"pptSpptW\": " << JsonOptInt(r.asus.ppt_sppt_w) << ",\n";
    os << "    \"pptFpptW\": " << JsonOptInt(r.asus.ppt_fppt_w) << ",\n";
    os << "    \"gpuBaseW\": " << JsonOptInt(r.asus.gpu_base_w) << ",\n";
    os << "    \"gpuAddW\": " << JsonOptInt(r.asus.gpu_add_w) << ",\n";
    os << "    \"gpuBoostW\": " << JsonOptInt(r.asus.gpu_boost_w) << ",\n";
    os << "    \"activePCores\": " << JsonOptInt(r.asus.active_p_cores) << ",\n";
    os << "    \"activeECores\": " << JsonOptInt(r.asus.active_e_cores) << ",\n";
    os << "    \"maxPCores\": " << JsonOptInt(r.asus.max_p_cores) << ",\n";
    os << "    \"maxECores\": " << JsonOptInt(r.asus.max_e_cores) << "\n";
    os << "  },\n";

    os << "  \"loadProbe\": {\n";
    os << "    \"ran\": " << (r.load_probe.ran ? "true" : "false") << ",\n";
    os << "    \"durationSec\": " << std::fixed << std::setprecision(2) << r.load_probe.duration_sec << ",\n";
    os << "    \"sampleCount\": " << r.load_probe.sample_count << ",\n";
    os << "    \"baseMhz\": " << std::setprecision(1) << r.load_probe.base_mhz << ",\n";
    os << "    \"burstAvgMhz\": " << r.load_probe.burst_avg_mhz << ",\n";
    os << "    \"sustainedAvgMhz\": " << r.load_probe.sustained_avg_mhz << ",\n";
    os << "    \"minPerfLimitPct\": " << JsonOptDouble(r.load_probe.min_perf_limit_pct) << ",\n";
    os << "    \"anyPerfLimitFlags\": " << (r.load_probe.any_perf_limit_flags ? "true" : "false") << ",\n";
    os << "    \"anyMhzLimitCap\": " << (r.load_probe.any_mhz_limit_cap ? "true" : "false") << ",\n";
    os << "    \"maxTempC\": " << JsonOptDouble(r.load_probe.max_temp_c) << ",\n";
    os << "    \"classification\": " << JsonStr(LoadClassificationToString(r.load_probe.classification)) << "\n";
    os << "  },\n";

    os << "  \"findings\": [\n";
    for (size_t i = 0; i < r.findings.size(); ++i) {
        const auto& f = r.findings[i];
        os << "    {\n";
        os << "      \"severity\": " << JsonStr(SeverityToString(f.severity)) << ",\n";
        os << "      \"category\": " << JsonStr(f.category) << ",\n";
        os << "      \"title\": " << JsonStr(f.title) << ",\n";
        os << "      \"observed\": " << JsonStr(f.observed) << ",\n";
        os << "      \"expected\": " << JsonStr(f.expected) << ",\n";
        os << "      \"explanation\": " << JsonStr(f.explanation) << ",\n";
        os << "      \"remediation\": " << JsonStr(f.remediation) << "\n";
        os << "    }" << (i + 1 < r.findings.size() ? "," : "") << "\n";
    }
    os << "  ]\n";
    os << "}\n";
    return os.str();
}

} // namespace plc
