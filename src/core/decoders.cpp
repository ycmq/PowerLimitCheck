#include "decoders.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>

namespace plc {

namespace {

// Convert civil date (proleptic Gregorian) to days since 1970-01-01 (Howard Hinnant algorithm).
int64_t DaysFromCivil(int y, unsigned m, unsigned d) {
    y -= (m <= 2) ? 1 : 0;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - static_cast<int>(era * 400));
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<int64_t>(doe) - 719468;
}

bool ContainsAscii(const std::string& haystack_lower, const char* needle_lower) {
    return haystack_lower.find(needle_lower) != std::string::npos;
}

bool ParseUintDigits(const std::string& s, size_t pos, size_t count, int& out) {
    if (pos + count > s.size()) return false;
    int val = 0;
    for (size_t i = 0; i < count; ++i) {
        unsigned char c = static_cast<unsigned char>(s[pos + i]);
        if (c < '0' || c > '9') return false;
        val = val * 10 + (c - '0');
    }
    out = val;
    return true;
}

} // namespace

std::string ToLowerAscii(const std::string& s) {
    std::string out = s;
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}

std::string TrimAscii(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) {
        ++start;
    }
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) {
        --end;
    }
    return s.substr(start, end - start);
}

std::string NormalizeGuid(const std::string& guid) {
    std::string g = TrimAscii(ToLowerAscii(guid));
    if (g.size() >= 2 && g.front() == '{' && g.back() == '}') {
        g = g.substr(1, g.size() - 2);
    }
    return g;
}

OemBrand DetectOemBrand(const std::string& manufacturer, const std::string& model, const std::string& system_family) {
    const std::string mfg = ToLowerAscii(manufacturer);
    const std::string mdl = ToLowerAscii(model);
    const std::string fam = ToLowerAscii(system_family);

    if (ContainsAscii(mfg, "lenovo") ||
        ContainsAscii(mdl, "thinkpad") || ContainsAscii(fam, "thinkpad") ||
        ContainsAscii(mdl, "thinkbook") || ContainsAscii(fam, "thinkbook") ||
        ContainsAscii(mdl, "ideapad") || ContainsAscii(fam, "ideapad") ||
        ContainsAscii(mdl, "legion") || ContainsAscii(fam, "legion") ||
        ContainsAscii(mdl, "loq ") || ContainsAscii(fam, "loq ") ||
        ContainsAscii(mdl, "yoga") || ContainsAscii(fam, "yoga")) {
        return OemBrand::Lenovo;
    }
    if (ContainsAscii(mfg, "asus") || ContainsAscii(mfg, "asustek") ||
        ContainsAscii(mdl, "zenbook") || ContainsAscii(fam, "zenbook") ||
        ContainsAscii(mdl, "vivobook") || ContainsAscii(fam, "vivobook") ||
        ContainsAscii(mdl, "rog ") || ContainsAscii(fam, "rog ") ||
        ContainsAscii(mdl, "tuf ") || ContainsAscii(fam, "tuf ") ||
        ContainsAscii(mdl, "zephyrus") || ContainsAscii(fam, "zephyrus") ||
        ContainsAscii(mdl, "proart") || ContainsAscii(fam, "proart")) {
        return OemBrand::Asus;
    }
    if (!TrimAscii(manufacturer).empty() || !TrimAscii(model).empty() || !TrimAscii(system_family).empty()) {
        return OemBrand::Other;
    }
    return OemBrand::Unknown;
}

LenovoFamily DetectLenovoFamily(const std::string& model, const std::string& system_family) {
    const std::string combined = ToLowerAscii(model + " " + system_family);
    if (ContainsAscii(combined, "thinkpad"))  return LenovoFamily::ThinkPad;
    if (ContainsAscii(combined, "thinkbook")) return LenovoFamily::ThinkBook;
    if (ContainsAscii(combined, "legion"))    return LenovoFamily::Legion;
    if (ContainsAscii(combined, "loq"))       return LenovoFamily::LOQ;
    if (ContainsAscii(combined, "ideapad") || ContainsAscii(combined, "yoga")) {
        return LenovoFamily::IdeaPadYoga;
    }
    if (!TrimAscii(combined).empty()) return LenovoFamily::Other;
    return LenovoFamily::Unknown;
}

std::optional<int> DecodeAsusDsts(uint32_t raw) {
    // ATKACPI DSTS sets bit 16 (0x00010000) to indicate the device ID is supported/present.
    if ((raw & 0x00010000u) == 0) {
        return std::nullopt;
    }
    return static_cast<int>(raw - 0x00010000u);
}

std::string DecodeAsusRogMode(int val) {
    switch (val) {
        case 0: return "Balanced";
        case 1: return "Turbo";
        case 2: return "Silent";
        case 3: return "Full Speed";
        case 4: return "Manual";
        default: return "Unknown (" + std::to_string(val) + ")";
    }
}

std::string DecodeAsusVivoMode(int val) {
    // Endpoint 0x00110019 swaps 1 (Whisper/Silent) and 2 (Performance) relative to 0x00120075.
    switch (val) {
        case 0: return "Standard / Balanced";
        case 1: return "Whisper / Silent";
        case 2: return "Performance";
        case 3: return "Full Speed";
        default: return "Unknown (" + std::to_string(val) + ")";
    }
}

bool IsAsusUsbcOnlyCharger(int charger_mode) {
    // Bit 0 (0x1) = Barrel AC adapter, Bit 1 (0x2) = USB-C PD charger.
    return charger_mode > 0 && (charger_mode & 0x1) == 0;
}

std::pair<int, int> DecodeAsusCores(int val) {
    if (val < 0) return {-1, -1};
    int e_cores = (val >> 8) & 0xFF;
    int p_cores = val & 0xFF;
    return {e_cores, p_cores};
}

std::string DecodeLenovoSmartFanMode(int raw) {
    switch (raw) {
        case 1:   return "Quiet";
        case 2:   return "Balance";
        case 3:   return "Performance";
        case 224: return "Extreme";
        case 255: return "Custom";
        default:  return "Unknown (" + std::to_string(raw) + ")";
    }
}

std::string DecodeLenovoSmartFanModeForFamily(int raw, LenovoFamily family) {
    if (family == LenovoFamily::ThinkBook || family == LenovoFamily::IdeaPadYoga) {
        switch (raw) {
            case 1:   return "Battery Saving / Quiet";
            case 2:   return "Intelligent Cooling / Auto";
            case 3:   return "Extreme Performance";
            case 224: return "Extreme";
            case 255: return "Custom";
            default:  return "Unknown (" + std::to_string(raw) + ")";
        }
    }
    return DecodeLenovoSmartFanMode(raw);
}

std::string DecodeLenovoLitsPscSetting(uint32_t val) {
    switch (val) {
        case 0:  return "Unset / Stuck (0)";
        case 2:  return "Energy Savings (~20W cap)";
        case 3:  return "Power Saver / Cool & Quiet";
        case 5:  return "Balanced";
        case 7:  return "High / Best Performance";
        default: return "Custom/Unknown (" + std::to_string(val) + ")";
    }
}

uint32_t AdjustLenovoCapIdForMode(uint32_t base_id, int raw_mode) {
    return (base_id & 0xFFFF00FFu) | ((static_cast<uint32_t>(raw_mode) & 0xFFu) << 8);
}

std::string DecodeLenovoIgpuMode(int raw) {
    switch (raw) {
        case 0:  return "Default / Hybrid (raw 0)";
        case 1:  return "Hybrid / iGPU-enabled (raw 1)";
        case 2:  return "iGPU-Only (raw 2)";
        case 3:  return "Auto (raw 3)";
        case 4:  return "Hybrid-Auto (raw 4)";
        default: return "Mode raw " + std::to_string(raw);
    }
}

std::optional<std::pair<std::string, std::string>> ParseLenovoBiosSetting(const std::string& current_setting) {
    std::string trimmed = TrimAscii(current_setting);
    if (trimmed.empty()) return std::nullopt;
    size_t comma = trimmed.find(',');
    if (comma == std::string::npos) return std::nullopt;

    std::string name = TrimAscii(trimmed.substr(0, comma));
    std::string value = trimmed.substr(comma + 1);

    // Strip optional suffix like " [Optional:Enable,Disable]" or ";[Status:ShowOnly]"
    size_t opt_pos = value.find("[Optional:");
    if (opt_pos != std::string::npos) {
        value = value.substr(0, opt_pos);
    }
    size_t semi_pos = value.find(';');
    if (semi_pos != std::string::npos) {
        value = value.substr(0, semi_pos);
    }
    value = TrimAscii(value);
    if (name.empty() || value.empty()) return std::nullopt;
    return std::make_pair(name, value);
}

bool IsLenovoBiosSettingPowerRelated(const std::string& name) {
    const std::string n = ToLowerAscii(name);
    return ContainsAscii(n, "thermal") ||
           ContainsAscii(n, "cooling") ||
           ContainsAscii(n, "power") ||
           ContainsAscii(n, "speedstep") ||
           ContainsAscii(n, "quiet") ||
           ContainsAscii(n, "scheme") ||
           ContainsAscii(n, "turbo") ||
           ContainsAscii(n, "cpumode") ||
           ContainsAscii(n, "performance") ||
           ContainsAscii(n, "modeforac") ||
           ContainsAscii(n, "lapmode") ||
           ContainsAscii(n, "coolandquiet") ||
           ContainsAscii(n, "coremulti") ||
           ContainsAscii(n, "hyperthread") ||
           ContainsAscii(n, "simultaneousmulti") ||
           ContainsAscii(n, "cstate") ||
           ContainsAscii(n, "dptf");
}

bool IsLenovoBiosSettingPowerLimiting(const std::string& name, const std::string& value) {
    const std::string n = ToLowerAscii(name);
    const std::string v = ToLowerAscii(value);

    // Ignore Battery-only BIOS settings — we check AC power limiting.
    if (ContainsAscii(n, "battery") && !ContainsAscii(n, "ac")) {
        return false;
    }

    // Disabled multi-core / SMT in ThinkPad or ThinkBook BIOS
    if (ContainsAscii(n, "coremultiprocessing") ||
        ContainsAscii(n, "hyperthreading") ||
        ContainsAscii(n, "simultaneousmultithreading")) {
        return v == "disable" || v == "disabled" || v == "off" || v == "0";
    }

    const bool relevant_ac_setting =
        ContainsAscii(n, "adaptivethermalmanagementac") ||
        ContainsAscii(n, "schemeforac") ||
        ContainsAscii(n, "modeforac") ||
        ContainsAscii(n, "speedstepmodeac") ||
        ContainsAscii(n, "cpupowermanagement") ||
        ContainsAscii(n, "thermalmanagement") ||
        ContainsAscii(n, "thermalmode") ||
        ContainsAscii(n, "systemperformancemode") ||
        ContainsAscii(n, "performancemode") ||
        ContainsAscii(n, "powermode") ||
        ContainsAscii(n, "ultraperformancemode") ||
        ContainsAscii(n, "intelligentcooling") ||
        ContainsAscii(n, "quietmode") ||
        ContainsAscii(n, "turboboost") ||
        ContainsAscii(n, "intelspeedstep");

    if (!relevant_ac_setting) {
        return false;
    }

    if (ContainsAscii(n, "quietmode")) {
        return v == "enable" || v == "enabled" || v == "on" || v == "1";
    }
    if (ContainsAscii(n, "turboboost") || ContainsAscii(n, "ultraperformancemode")) {
        return v == "disable" || v == "disabled" || v == "off" || v == "0";
    }
    if (ContainsAscii(n, "cpupowermanagement") || ContainsAscii(n, "speedstepmodeac") || ContainsAscii(n, "intelspeedstep")) {
        if (v == "disable" || v == "disabled" || v == "automatic" || v == "batteryoptimized") {
            if (ContainsAscii(n, "cpupowermanagement") && v == "automatic") return false;
            return ContainsAscii(v, "battery") || ContainsAscii(v, "quiet") || ContainsAscii(v, "disable") || ContainsAscii(v, "low");
        }
        return false;
    }
    if (ContainsAscii(n, "intelligentcooling")) {
        return ContainsAscii(v, "battery") || ContainsAscii(v, "quiet") || ContainsAscii(v, "cool") || ContainsAscii(v, "silent");
    }

    // ThinkBook SystemPerformanceMode / PerformanceMode / PowerMode:
    // BatterySaving / Quiet / PowerSaver / LowPower are hard power caps;
    // IntelligentCooling / Balanced are handled as BalancedOemMode rather than Critical cap.
    if (ContainsAscii(n, "systemperformancemode") || ContainsAscii(n, "performancemode") || ContainsAscii(n, "powermode")) {
        return ContainsAscii(v, "battery") ||
               ContainsAscii(v, "quiet") ||
               ContainsAscii(v, "silent") ||
               ContainsAscii(v, "lowpower") ||
               ContainsAscii(v, "low power") ||
               ContainsAscii(v, "powersaver") ||
               ContainsAscii(v, "power saver");
    }

    // ThinkPad AdaptiveThermalManagementAC, SchemeForAC, ModeForAC, ThermalManagement
    return ContainsAscii(v, "battery") ||
           ContainsAscii(v, "quiet") ||
           ContainsAscii(v, "silent") ||
           ContainsAscii(v, "cool") ||
           ContainsAscii(v, "balanced") ||
           ContainsAscii(v, "lowpower") ||
           ContainsAscii(v, "low power") ||
           ContainsAscii(v, "powersaver") ||
           ContainsAscii(v, "power saver");
}

bool IsLenovoBiosSettingBalanced(const std::string& name, const std::string& value) {
    const std::string n = ToLowerAscii(name);
    const std::string v = ToLowerAscii(value);
    if (ContainsAscii(n, "battery") && !ContainsAscii(n, "ac")) {
        return false;
    }
    if (ContainsAscii(n, "systemperformancemode") || ContainsAscii(n, "performancemode") || ContainsAscii(n, "powermode")) {
        return ContainsAscii(v, "intelligent") || ContainsAscii(v, "balanced") || ContainsAscii(v, "auto");
    }
    return false;
}

std::string DecodeOverlayGuid(const std::string& guid_str) {
    const std::string g = NormalizeGuid(guid_str);
    if (g.empty() || g == "00000000-0000-0000-0000-000000000000") {
        return "Balanced";
    }
    if (g == "961cc777-2547-4f9d-8174-7d86181b8a7a") {
        return "Best Power Efficiency";
    }
    if (g == "3af9b8d9-7c97-431d-ad78-34a8bfea439f") {
        return "Better Performance";
    }
    if (g == "ded574b5-45a0-4f42-8737-46345c09c238") {
        return "Best Performance";
    }
    return "Custom Overlay (" + g + ")";
}

std::string DecodePlanGuidFallback(const std::string& guid_str) {
    const std::string g = NormalizeGuid(guid_str);
    if (g == "381b4222-f694-41f0-9685-ff5bb260df2e") return "Balanced";
    if (g == "8c5e7fda-e8bf-4a96-9a85-a6e23a8c635c") return "High Performance";
    if (g == "a1841308-3541-4fab-bc81-f71556f20b4a") return "Power Saver";
    if (g == "e9a42b02-d5df-448d-aa00-03f14749eb61") return "Ultimate Performance";
    return g.empty() ? "Unknown" : g;
}

std::string DecodeBoostMode(uint32_t val) {
    switch (val) {
        case 0: return "Disabled";
        case 1: return "Enabled";
        case 2: return "Aggressive";
        case 3: return "Efficient Enabled";
        case 4: return "Efficient Aggressive";
        case 5: return "Aggressive At Guaranteed";
        case 6: return "Efficient Aggressive At Guaranteed";
        default: return "Unknown (" + std::to_string(val) + ")";
    }
}

std::vector<std::string> DecodeNvmlThrottleReasons(uint64_t mask) {
    std::vector<std::string> tags;
    if (mask & kNvmlThrottleSwPowerCap)           tags.push_back("SwPowerCap");
    if (mask & kNvmlThrottleHwSlowdown)           tags.push_back("HwSlowdown");
    if (mask & kNvmlThrottleSwThermalSlowdown)    tags.push_back("SwThermalSlowdown");
    if (mask & kNvmlThrottleHwThermalSlowdown)    tags.push_back("HwThermalSlowdown");
    if (mask & kNvmlThrottleHwPowerBrakeSlowdown) tags.push_back("HwPowerBrakeSlowdown");
    if (mask & kNvmlThrottleBoardLimit)           tags.push_back("BoardLimit");
    if (mask & kNvmlThrottleAppsClocks)           tags.push_back("ApplicationsClocks");
    if (mask & kNvmlThrottleReliability)          tags.push_back("ReliabilityLimit");
    if (mask & kNvmlThrottleDisplayClockSetting)  tags.push_back("DisplayClockSetting");
    if (mask & kNvmlThrottleSyncBoost)            tags.push_back("SyncBoost");
    return tags;
}

std::optional<std::string> ExtractEventXmlTimestampIso(const std::string& xml) {
    const std::string key = "SystemTime=";
    size_t pos = xml.find(key);
    if (pos == std::string::npos) return std::nullopt;
    pos += key.size();
    if (pos >= xml.size()) return std::nullopt;
    char quote = xml[pos];
    if (quote != '\'' && quote != '"') return std::nullopt;
    ++pos;
    size_t end = xml.find(quote, pos);
    if (end == std::string::npos || end <= pos) return std::nullopt;
    return xml.substr(pos, end - pos);
}

std::optional<int64_t> ParseIsoUtcToEpochSec(const std::string& iso) {
    // Expected format: YYYY-MM-DDTHH:MM:SS[...Z]
    if (iso.size() < 19) return std::nullopt;
    if (iso[4] != '-' || iso[7] != '-' || (iso[10] != 'T' && iso[10] != ' ') ||
        iso[13] != ':' || iso[16] != ':') {
        return std::nullopt;
    }
    int year = 0, month = 0, day = 0, hour = 0, min = 0, sec = 0;
    if (!ParseUintDigits(iso, 0, 4, year) ||
        !ParseUintDigits(iso, 5, 2, month) ||
        !ParseUintDigits(iso, 8, 2, day) ||
        !ParseUintDigits(iso, 11, 2, hour) ||
        !ParseUintDigits(iso, 14, 2, min) ||
        !ParseUintDigits(iso, 17, 2, sec)) {
        return std::nullopt;
    }
    if (month < 1 || month > 12 || day < 1 || day > 31 || hour > 23 || min > 59 || sec > 60) {
        return std::nullopt;
    }
    int64_t days = DaysFromCivil(year, static_cast<unsigned>(month), static_cast<unsigned>(day));
    return days * 86400LL + hour * 3600LL + min * 60LL + sec;
}

std::optional<int64_t> ParseEventXmlTimestampEpochSec(const std::string& xml) {
    auto iso = ExtractEventXmlTimestampIso(xml);
    if (!iso.has_value()) return std::nullopt;
    return ParseIsoUtcToEpochSec(*iso);
}

std::optional<int> ParseEvent37DurationSec(const std::string& xml) {
    // Kernel-Processor-Power Event 37 XML usually has:
    //   <Data Name='Duration'>71</Data> or <Data Name="TimeInReducedPerformanceState">...</Data>
    // Also sometimes a localized message contains "for 71 seconds".
    const char* data_names[] = {
        "Name='Duration'",
        "Name=\"Duration\"",
        "Name='Time'",
        "Name=\"Time\"",
        "Name='ReducedStateDuration'",
        "Name=\"ReducedStateDuration\"",
        "Name='TimeInReducedPerformanceState'",
        "Name=\"TimeInReducedPerformanceState\""
    };

    for (const char* name_attr : data_names) {
        size_t pos = xml.find(name_attr);
        if (pos == std::string::npos) continue;
        size_t gt = xml.find('>', pos);
        if (gt == std::string::npos) continue;
        size_t lt = xml.find('<', gt + 1);
        if (lt == std::string::npos) continue;
        std::string val_str = TrimAscii(xml.substr(gt + 1, lt - gt - 1));
        if (!val_str.empty() && std::all_of(val_str.begin(), val_str.end(), [](unsigned char c) {
                return c >= '0' && c <= '9';
            })) {
            return static_cast<int>(std::strtol(val_str.c_str(), nullptr, 10));
        }
    }

    // Fallback: look for "for N seconds"
    const std::string lower = ToLowerAscii(xml);
    size_t sec_pos = lower.find(" seconds");
    if (sec_pos != std::string::npos) {
        size_t end = sec_pos;
        while (end > 0 && lower[end - 1] == ' ') --end;
        size_t start = end;
        while (start > 0 && lower[start - 1] >= '0' && lower[start - 1] <= '9') --start;
        if (start < end) {
            return static_cast<int>(std::strtol(lower.substr(start, end - start).c_str(), nullptr, 10));
        }
    }
    return std::nullopt;
}

std::vector<Event37Record> FilterPostBootEvent37s(
    const std::vector<Event37Record>& event37s,
    const std::vector<int64_t>& boot_timestamps,
    int64_t boot_window_sec) {
    std::vector<Event37Record> filtered;
    filtered.reserve(event37s.size());
    for (const auto& ev : event37s) {
        bool near_boot = false;
        for (int64_t boot_ts : boot_timestamps) {
            if (ev.timestamp_epoch_sec >= boot_ts &&
                ev.timestamp_epoch_sec <= boot_ts + boot_window_sec) {
                near_boot = true;
                break;
            }
        }
        if (!near_boot) {
            filtered.push_back(ev);
        }
    }
    return filtered;
}

} // namespace plc
