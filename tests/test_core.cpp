#include "../src/core/analyzer.h"
#include "../src/core/decoders.h"
#include "../src/core/model.h"
#include "../src/core/report_format.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace {

int g_tests_run = 0;
int g_tests_failed = 0;

void Expect(bool cond, const char* expr, int line) {
    ++g_tests_run;
    if (!cond) {
        ++g_tests_failed;
        std::fprintf(stderr, "FAIL [line %d]: %s\n", line, expr);
    }
}

#define EXPECT(expr) Expect((expr), #expr, __LINE__)

plc::DiagnosticReport BaseHealthyReport(plc::OemBrand brand) {
    plc::DiagnosticReport r;
    r.timestamp_iso = "2026-12-23T07:00:00Z";
    r.identity.brand = brand;
    r.identity.manufacturer = (brand == plc::OemBrand::Lenovo) ? "LENOVO" :
                              (brand == plc::OemBrand::Asus)   ? "ASUSTeK COMPUTER INC." : "Acme";
    r.identity.model = "TestBook Pro 16";
    r.identity.bios_version = "BIOS1.0";
    r.identity.cpu_name = "Test CPU";
    r.identity.logical_cores = 16;
    r.identity.is_admin = true;

    r.win_power.query_ok = true;
    r.win_power.ac_online = true;
    r.win_power.battery_percent = 95;
    r.win_power.energy_saver_active = false;
    r.win_power.active_plan_guid = "381b4222-f694-41f0-9685-ff5bb260df2e";
    r.win_power.active_plan_name = "Balanced";
    r.win_power.effective_overlay_guid = "ded574b5-45a0-4f42-8737-46345c09c238";
    r.win_power.effective_overlay_name = "Best Performance";
    r.win_power.boost_mode = 2;
    r.win_power.proc_throttle_max_pct = 100;
    r.win_power.proc_info_max_mhz = 3000;
    r.win_power.proc_info_max_mhz_limit = 3000;
    r.win_power.pdh_ok = true;
    r.win_power.processor_freq_mhz = 3000.0;
    r.win_power.pct_processor_performance = 120.0;
    r.win_power.effective_mhz = 3600.0;
    r.win_power.pct_performance_limit = 100.0;
    r.win_power.perf_limit_flags = 0;

    r.event_log.access_ok = true;
    return r;
}

void TestBrandDetection() {
    EXPECT(plc::DetectOemBrand("LENOVO", "83DV") == plc::OemBrand::Lenovo);
    EXPECT(plc::DetectOemBrand("Unknown", "ThinkPad X1 Carbon") == plc::OemBrand::Lenovo);
    EXPECT(plc::DetectOemBrand("ASUSTeK COMPUTER INC.", "ROG Zephyrus G14") == plc::OemBrand::Asus);
    EXPECT(plc::DetectOemBrand("ASUS", "Zenbook 14") == plc::OemBrand::Asus);
    EXPECT(plc::DetectOemBrand("Dell Inc.", "XPS 15") == plc::OemBrand::Other);
    EXPECT(plc::DetectOemBrand("", "") == plc::OemBrand::Unknown);
}

void TestAsusDecodersAndRules() {
    // DSTS presence bit 0x00010000
    EXPECT(!plc::DecodeAsusDsts(0x00000000u).has_value());
    EXPECT(plc::DecodeAsusDsts(0x00010000u).value() == 0);
    EXPECT(plc::DecodeAsusDsts(0x00010002u).value() == 2);

    // ROG vs VivoBook swapped Silent/Performance IDs!
    EXPECT(plc::DecodeAsusRogMode(0) == "Balanced");
    EXPECT(plc::DecodeAsusRogMode(1) == "Turbo");
    EXPECT(plc::DecodeAsusRogMode(2) == "Silent");
    EXPECT(plc::DecodeAsusVivoMode(0) == "Standard / Balanced");
    EXPECT(plc::DecodeAsusVivoMode(1) == "Whisper / Silent");
    EXPECT(plc::DecodeAsusVivoMode(2) == "Performance");

    // Charger mode
    EXPECT(plc::IsAsusUsbcOnlyCharger(2));
    EXPECT(!plc::IsAsusUsbcOnlyCharger(1));
    EXPECT(!plc::IsAsusUsbcOnlyCharger(3)); // Barrel + USB-C
    EXPECT(!plc::IsAsusUsbcOnlyCharger(0));

    // Core decode
    auto [ec, pc] = plc::DecodeAsusCores(0x0806);
    EXPECT(ec == 8 && pc == 6);

    // ROG Silent -> OemPowerLimited
    {
        auto r = BaseHealthyReport(plc::OemBrand::Asus);
        r.asus.atkacpi_connected = true;
        r.asus.rog_perf_mode_raw = 2;
        plc::AnalyzeSystem(r);
        EXPECT(r.verdict == plc::VerdictLevel::OemPowerLimited);
        EXPECT(r.oem_profile_label == "ASUS Silent");
    }

    // VivoBook 1 -> Whisper/Silent -> OemPowerLimited (NOT Performance!)
    {
        auto r = BaseHealthyReport(plc::OemBrand::Asus);
        r.asus.atkacpi_connected = true;
        r.asus.vivo_perf_mode_raw = 1;
        plc::AnalyzeSystem(r);
        EXPECT(r.verdict == plc::VerdictLevel::OemPowerLimited);
    }

    // VivoBook 2 -> Performance -> FullPerformance!
    {
        auto r = BaseHealthyReport(plc::OemBrand::Asus);
        r.asus.atkacpi_connected = true;
        r.asus.vivo_perf_mode_raw = 2;
        plc::AnalyzeSystem(r);
        EXPECT(r.verdict == plc::VerdictLevel::FullPerformance);
    }

    // USB-C PD only charger -> OemPowerLimited
    {
        auto r = BaseHealthyReport(plc::OemBrand::Asus);
        r.asus.atkacpi_connected = true;
        r.asus.rog_perf_mode_raw = 1;
        r.asus.charger_mode_raw = 2;
        plc::AnalyzeSystem(r);
        EXPECT(r.verdict == plc::VerdictLevel::OemPowerLimited);
        EXPECT(r.power_source_label.find("USB-C") != std::string::npos);
    }

    // Disabled cores -> OemPowerLimited
    {
        auto r = BaseHealthyReport(plc::OemBrand::Asus);
        r.asus.atkacpi_connected = true;
        r.asus.rog_perf_mode_raw = 1;
        r.asus.active_p_cores = 4;
        r.asus.active_e_cores = 4;
        r.asus.max_p_cores = 6;
        r.asus.max_e_cores = 8;
        plc::AnalyzeSystem(r);
        EXPECT(r.verdict == plc::VerdictLevel::OemPowerLimited);
    }
}

void TestLenovoDecodersAndRules() {
    EXPECT(plc::DecodeLenovoSmartFanMode(1) == "Quiet");
    EXPECT(plc::DecodeLenovoSmartFanMode(2) == "Balance");
    EXPECT(plc::DecodeLenovoSmartFanMode(3) == "Performance");
    EXPECT(plc::DecodeLenovoSmartFanMode(224) == "Extreme");
    EXPECT(plc::DecodeLenovoSmartFanMode(255) == "Custom");

    EXPECT(plc::AdjustLenovoCapIdForMode(0x0102FF00u, 3) == 0x01020300u);
    EXPECT(plc::AdjustLenovoCapIdForMode(0x0202FF00u, 1) == 0x02020100u);

    auto bs = plc::ParseLenovoBiosSetting("AdaptiveThermalManagementAC,BatteryOptimized [Optional:MaximizePerformance,Balanced]");
    EXPECT(bs.has_value());
    EXPECT(bs->first == "AdaptiveThermalManagementAC");
    EXPECT(bs->second == "BatteryOptimized");
    EXPECT(plc::IsLenovoBiosSettingPowerLimiting(bs->first, bs->second));
    EXPECT(!plc::IsLenovoBiosSettingPowerLimiting("AdaptiveThermalManagementAC", "MaximizePerformance"));
    EXPECT(!plc::IsLenovoBiosSettingPowerLimiting("AdaptiveThermalManagementBattery", "BatteryOptimized"));

    // Smart Fan Balance -> BalancedOemMode
    {
        auto r = BaseHealthyReport(plc::OemBrand::Lenovo);
        r.lenovo.gamezone_available = true;
        r.lenovo.smart_fan_mode_raw = 2;
        r.lenovo.real_thermal_mode_raw = 2;
        plc::AnalyzeSystem(r);
        EXPECT(r.verdict == plc::VerdictLevel::BalancedOemMode);
    }

    // Real thermal mode stuck in Quiet -> OemPowerLimited
    {
        auto r = BaseHealthyReport(plc::OemBrand::Lenovo);
        r.lenovo.gamezone_available = true;
        r.lenovo.smart_fan_mode_raw = 3;
        r.lenovo.real_thermal_mode_raw = 1;
        plc::AnalyzeSystem(r);
        EXPECT(r.verdict == plc::VerdictLevel::OemPowerLimited);
    }

    // Low-wattage adapter (IsACFitForOC == 0) -> OemPowerLimited
    {
        auto r = BaseHealthyReport(plc::OemBrand::Lenovo);
        r.lenovo.gamezone_available = true;
        r.lenovo.smart_fan_mode_raw = 3;
        r.lenovo.ac_fit_for_oc = 0;
        plc::AnalyzeSystem(r);
        EXPECT(r.verdict == plc::VerdictLevel::OemPowerLimited);
    }

    // PL1 >10% below Performance default -> OemPowerLimited
    {
        auto r = BaseHealthyReport(plc::OemBrand::Lenovo);
        r.lenovo.gamezone_available = true;
        r.lenovo.other_method_available = true;
        r.lenovo.smart_fan_mode_raw = 3;
        r.lenovo.cpu_pl1_spl = {55, 80, 95, 115};
        plc::AnalyzeSystem(r);
        EXPECT(r.verdict == plc::VerdictLevel::OemPowerLimited);
    }

    // ThinkPad BIOS setting capping AC -> OemPowerLimited
    {
        auto r = BaseHealthyReport(plc::OemBrand::Lenovo);
        r.identity.model = "21D90012US";
        r.identity.system_family = "ThinkPad P15v Gen 3";
        r.identity.lenovo_family = plc::DetectLenovoFamily(r.identity.model, r.identity.system_family);
        EXPECT(r.identity.lenovo_family == plc::LenovoFamily::ThinkPad);
        r.lenovo.bios_settings.push_back({"AdaptiveThermalManagementAC", "Balanced"});
        plc::AnalyzeSystem(r);
        EXPECT(r.verdict == plc::VerdictLevel::OemPowerLimited);
        EXPECT(r.oem_profile_label.find("ThinkPad") != std::string::npos);
    }

    // ThinkPad LITSSVC Win11 24H2 unset/stuck bug (CurrentSetting = 0) -> OemPowerLimited
    {
        auto r = BaseHealthyReport(plc::OemBrand::Lenovo);
        r.identity.model = "21HM002GUS";
        r.identity.system_family = "ThinkPad T14s Gen 4";
        r.identity.lenovo_family = plc::DetectLenovoFamily(r.identity.model, r.identity.system_family);
        r.lenovo.services_running.lits_svc = true;
        r.lenovo.lits_key_present = true;
        r.lenovo.lits_psc_current_setting = 0;
        plc::AnalyzeSystem(r);
        EXPECT(r.verdict == plc::VerdictLevel::OemPowerLimited);
    }

    // ThinkPad LITSSVC Energy Savings (2) -> OemPowerLimited
    {
        auto r = BaseHealthyReport(plc::OemBrand::Lenovo);
        r.identity.system_family = "ThinkPad P16s Gen 3";
        r.identity.lenovo_family = plc::LenovoFamily::ThinkPad;
        r.lenovo.services_running.lits_svc = true;
        r.lenovo.lits_psc_current_setting = 2;
        plc::AnalyzeSystem(r);
        EXPECT(r.verdict == plc::VerdictLevel::OemPowerLimited);
    }

    // ThinkPad LITSSVC Balanced (5) -> BalancedOemMode with ThinkPad guidance
    {
        auto r = BaseHealthyReport(plc::OemBrand::Lenovo);
        r.identity.system_family = "ThinkPad X1 Carbon Gen 12";
        r.identity.lenovo_family = plc::LenovoFamily::ThinkPad;
        r.lenovo.services_running.lits_svc = true;
        r.lenovo.lits_psc_current_setting = 5;
        plc::AnalyzeSystem(r);
        EXPECT(r.verdict == plc::VerdictLevel::BalancedOemMode);
        EXPECT(r.top_remediation.find("Fn+T") != std::string::npos);
    }

    // ThinkPad LITSSVC High Performance (7) -> FullPerformance
    {
        auto r = BaseHealthyReport(plc::OemBrand::Lenovo);
        r.identity.system_family = "ThinkPad X1 Carbon Gen 12";
        r.identity.lenovo_family = plc::LenovoFamily::ThinkPad;
        r.lenovo.services_running.lits_svc = true;
        r.lenovo.lits_psc_current_setting = 7;
        plc::AnalyzeSystem(r);
        EXPECT(r.verdict == plc::VerdictLevel::FullPerformance);
    }

    // ThinkBook family detection & BIOS SystemPerformanceMode (BatterySaving vs IntelligentCooling)
    {
        EXPECT(plc::DetectOemBrand("LENOVO", "21KG", "ThinkBook 14 G6 IRL") == plc::OemBrand::Lenovo);
        EXPECT(plc::DetectLenovoFamily("21KG", "ThinkBook 14 G6 IRL") == plc::LenovoFamily::ThinkBook);
        EXPECT(plc::DecodeLenovoSmartFanModeForFamily(1, plc::LenovoFamily::ThinkBook) == "Battery Saving / Quiet");
        EXPECT(plc::DecodeLenovoSmartFanModeForFamily(2, plc::LenovoFamily::ThinkBook) == "Intelligent Cooling / Auto");
        EXPECT(plc::DecodeLenovoSmartFanModeForFamily(3, plc::LenovoFamily::ThinkBook) == "Extreme Performance");

        auto r_cap = BaseHealthyReport(plc::OemBrand::Lenovo);
        r_cap.identity.model = "21KG";
        r_cap.identity.system_family = "ThinkBook 14 G6 IRL";
        r_cap.identity.lenovo_family = plc::LenovoFamily::ThinkBook;
        r_cap.lenovo.bios_settings.push_back({"SystemPerformanceMode", "BatterySaving"});
        plc::AnalyzeSystem(r_cap);
        EXPECT(r_cap.verdict == plc::VerdictLevel::OemPowerLimited);
        EXPECT(r_cap.top_remediation.find("F2") != std::string::npos);

        auto r_bal = BaseHealthyReport(plc::OemBrand::Lenovo);
        r_bal.identity.model = "21KG";
        r_bal.identity.system_family = "ThinkBook 14 G6 IRL";
        r_bal.identity.lenovo_family = plc::LenovoFamily::ThinkBook;
        r_bal.lenovo.bios_settings.push_back({"SystemPerformanceMode", "IntelligentCooling"});
        plc::AnalyzeSystem(r_bal);
        EXPECT(r_bal.verdict == plc::VerdictLevel::BalancedOemMode);
        EXPECT(r_bal.top_remediation.find("Fn+Q") != std::string::npos);

        auto r_smt = BaseHealthyReport(plc::OemBrand::Lenovo);
        r_smt.identity.lenovo_family = plc::LenovoFamily::ThinkPad;
        r_smt.lenovo.bios_settings.push_back({"HyperThreading", "Disable"});
        plc::AnalyzeSystem(r_smt);
        EXPECT(r_smt.verdict == plc::VerdictLevel::OemPowerLimited);
    }
}

void TestWindowsAndNvmlAndPrecedence() {
    EXPECT(plc::DecodeOverlayGuid("961cc777-2547-4f9d-8174-7d86181b8a7a") == "Best Power Efficiency");
    EXPECT(plc::DecodeOverlayGuid("{DED574B5-45A0-4F42-8737-46345C09C238}") == "Best Performance");
    EXPECT(plc::DecodeOverlayGuid("00000000-0000-0000-0000-000000000000") == "Balanced");
    EXPECT(plc::DecodeBoostMode(0) == "Disabled");
    EXPECT(plc::DecodeBoostMode(2) == "Aggressive");

    // Battery -> WindowsOrBatteryLimited
    {
        auto r = BaseHealthyReport(plc::OemBrand::Other);
        r.win_power.ac_online = false;
        plc::AnalyzeSystem(r);
        EXPECT(r.verdict == plc::VerdictLevel::WindowsOrBatteryLimited);
    }

    // Boost disabled -> WindowsOrBatteryLimited
    {
        auto r = BaseHealthyReport(plc::OemBrand::Other);
        r.win_power.boost_mode = 0;
        plc::AnalyzeSystem(r);
        EXPECT(r.verdict == plc::VerdictLevel::WindowsOrBatteryLimited);
    }

    // Max processor state 90% -> WindowsOrBatteryLimited
    {
        auto r = BaseHealthyReport(plc::OemBrand::Other);
        r.win_power.proc_throttle_max_pct = 90;
        plc::AnalyzeSystem(r);
        EXPECT(r.verdict == plc::VerdictLevel::WindowsOrBatteryLimited);
    }

    // Passive cooling on AC -> WindowsOrBatteryLimited
    {
        auto r = BaseHealthyReport(plc::OemBrand::Other);
        r.win_power.cooling_policy_active = 0;
        plc::AnalyzeSystem(r);
        EXPECT(r.verdict == plc::VerdictLevel::WindowsOrBatteryLimited);
    }

    // MhzLimit < 95% MaxMhz without thermal -> OemPowerLimited
    {
        auto r = BaseHealthyReport(plc::OemBrand::Other);
        r.win_power.proc_info_max_mhz = 3000;
        r.win_power.proc_info_max_mhz_limit = 1600;
        plc::AnalyzeSystem(r);
        EXPECT(r.verdict == plc::VerdictLevel::OemPowerLimited);
    }

    // PDH % Performance Limit < 95% without thermal -> OemPowerLimited
    {
        auto r = BaseHealthyReport(plc::OemBrand::Other);
        r.win_power.pct_performance_limit = 72.0;
        plc::AnalyzeSystem(r);
        EXPECT(r.verdict == plc::VerdictLevel::OemPowerLimited);
    }

    // NVML enforced TGP < 90% default -> OemPowerLimited
    {
        auto r = BaseHealthyReport(plc::OemBrand::Other);
        plc::NvmlGpuSnapshot g;
        g.present = true;
        g.name = "RTX 4070 Laptop GPU";
        g.default_limit_w = 115.0;
        g.enforced_limit_w = 55.0;
        r.gpus.push_back(g);
        plc::AnalyzeSystem(r);
        EXPECT(r.verdict == plc::VerdictLevel::OemPowerLimited);
    }

    // NVML HwPowerBrakeSlowdown -> OemPowerLimited
    {
        auto r = BaseHealthyReport(plc::OemBrand::Other);
        plc::NvmlGpuSnapshot g;
        g.present = true;
        g.name = "RTX 4060 Laptop GPU";
        g.throttle_reasons = plc::kNvmlThrottleHwPowerBrakeSlowdown;
        r.gpus.push_back(g);
        plc::AnalyzeSystem(r);
        EXPECT(r.verdict == plc::VerdictLevel::OemPowerLimited);
    }

    // OEM limit takes precedence over Windows/Battery warning
    {
        auto r = BaseHealthyReport(plc::OemBrand::Asus);
        r.win_power.boost_mode = 0;
        r.asus.atkacpi_connected = true;
        r.asus.rog_perf_mode_raw = 2;
        plc::AnalyzeSystem(r);
        EXPECT(r.verdict == plc::VerdictLevel::OemPowerLimited);
    }

    // Inconclusive when no probes succeeded
    {
        plc::DiagnosticReport r;
        plc::AnalyzeSystem(r);
        EXPECT(r.verdict == plc::VerdictLevel::Inconclusive);
    }
}

void TestEventLogXmlAndFilter() {
    const std::string boot_xml =
        "<Event><System><TimeCreated SystemTime='2026-12-22T10:00:00.000Z'/></System></Event>";
    const std::string ev_near_boot_xml =
        "<Event><System><TimeCreated SystemTime='2026-12-22T10:05:30.000Z'/></System>"
        "<EventData><Data Name='Duration'>71</Data></EventData></Event>";
    const std::string ev_later_xml =
        "<Event><System><TimeCreated SystemTime='2026-12-22T12:00:00.000Z'/></System>"
        "<EventData><Data Name=\"TimeInReducedPerformanceState\">120</Data></EventData></Event>";

    auto boot_ts = plc::ParseEventXmlTimestampEpochSec(boot_xml);
    auto near_ts = plc::ParseEventXmlTimestampEpochSec(ev_near_boot_xml);
    auto later_ts = plc::ParseEventXmlTimestampEpochSec(ev_later_xml);
    EXPECT(boot_ts.has_value() && near_ts.has_value() && later_ts.has_value());
    EXPECT(*near_ts - *boot_ts == 330);
    EXPECT(*later_ts - *boot_ts == 7200);
    EXPECT(plc::ParseEvent37DurationSec(ev_near_boot_xml).value() == 71);
    EXPECT(plc::ParseEvent37DurationSec(ev_later_xml).value() == 120);

    std::vector<plc::Event37Record> events = {
        {*near_ts, "2026-12-22T10:05:30.000Z", 71},
        {*later_ts, "2026-12-22T12:00:00.000Z", 120}
    };
    auto filtered = plc::FilterPostBootEvent37s(events, {*boot_ts}, 600);
    EXPECT(filtered.size() == 1);
    EXPECT(filtered[0].duration_sec == 120);
}

void TestLoadProbeClassifier() {
    // 1. Healthy full speed
    {
        std::vector<plc::LoadSample> s;
        for (int i = 0; i <= 24; ++i) {
            s.push_back({i * 0.25, 3600.0, 100.0, 0, false, 72.0, 100.0, std::nullopt, 0});
        }
        auto res = plc::ClassifyLoadProbe(s, 3000.0);
        EXPECT(res.classification == plc::LoadClassification::HealthyFullSpeed);
    }

    // 2. OEM power cap while cool
    {
        std::vector<plc::LoadSample> s;
        for (int i = 0; i <= 24; ++i) {
            s.push_back({i * 0.25, 1900.0, 78.0, 1, false, 64.0, 100.0, std::nullopt, 0});
        }
        auto res = plc::ClassifyLoadProbe(s, 3000.0);
        EXPECT(res.classification == plc::LoadClassification::OemPowerOrFirmwareCap);
    }

    // 3. Sustained power droop (burst > 110% base, sustained 75-99% base, cool)
    {
        std::vector<plc::LoadSample> s;
        for (int i = 0; i <= 24; ++i) {
            double t = i * 0.25;
            double mhz = (t <= 1.5) ? 3800.0 : 2650.0;
            s.push_back({t, mhz, 100.0, 0, false, 74.0, 100.0, std::nullopt, 0});
        }
        auto res = plc::ClassifyLoadProbe(s, 3000.0);
        EXPECT(res.classification == plc::LoadClassification::SustainedPowerDroop);
    }

    // 4. Thermal throttling
    {
        std::vector<plc::LoadSample> s;
        for (int i = 0; i <= 24; ++i) {
            s.push_back({i * 0.25, 2100.0, 80.0, 1, false, 95.0, 90.0, std::nullopt, 0});
        }
        auto res = plc::ClassifyLoadProbe(s, 3000.0);
        EXPECT(res.classification == plc::LoadClassification::ThermalThrottling);
    }
}

void TestReportFormatting() {
    auto r = BaseHealthyReport(plc::OemBrand::Lenovo);
    r.identity.model = "Legion \"5\" Pro\\16\nTest";
    r.lenovo.gamezone_available = true;
    r.lenovo.smart_fan_mode_raw = 1;
    plc::AnalyzeSystem(r);

    std::string txt = plc::FormatTextReport(r);
    EXPECT(txt.find("OEM_POWER_LIMITED") != std::string::npos);
    EXPECT(txt.find("Legion \"5\" Pro") != std::string::npos);

    std::string js = plc::FormatJsonReport(r);
    EXPECT(js.find("\\\"5\\\"") != std::string::npos);
    EXPECT(js.find("\\\\16\\nTest") != std::string::npos);
    EXPECT(js.front() == '{' && js.back() == '\n');

    // Emit sample JSON to stdout only if requested via env var (for python json.loads check)
    if (std::getenv("PLC_DUMP_JSON") != nullptr) {
        std::puts(js.c_str());
    }
}

} // namespace

int main() {
    TestBrandDetection();
    TestAsusDecodersAndRules();
    TestLenovoDecodersAndRules();
    TestWindowsAndNvmlAndPrecedence();
    TestEventLogXmlAndFilter();
    TestLoadProbeClassifier();
    TestReportFormatting();

    std::printf("Ran %d assertions, %d failed.\n", g_tests_run, g_tests_failed);
    return g_tests_failed == 0 ? 0 : 1;
}
