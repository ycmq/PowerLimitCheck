#pragma once

#include "model.h"

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace plc {

// String helpers
std::string ToLowerAscii(const std::string& s);
std::string TrimAscii(const std::string& s);
std::string NormalizeGuid(const std::string& guid);

// OEM brand & family detection
OemBrand DetectOemBrand(const std::string& manufacturer, const std::string& model, const std::string& system_family = "");
LenovoFamily DetectLenovoFamily(const std::string& model, const std::string& system_family);

// ASUS ATKACPI DSTS decoders
std::optional<int> DecodeAsusDsts(uint32_t raw);
std::string DecodeAsusRogMode(int val);
// CRITICAL: VivoBook/ZenBook endpoint 0x00110019 swaps Silent (1) and Performance (2) vs ROG/TUF (0x00120075).
std::string DecodeAsusVivoMode(int val);
bool IsAsusUsbcOnlyCharger(int charger_mode);
std::pair<int, int> DecodeAsusCores(int val); // {e_cores, p_cores}

// Lenovo WMI, LITS & BIOS decoders
std::string DecodeLenovoSmartFanMode(int raw);
std::string DecodeLenovoSmartFanModeForFamily(int raw, LenovoFamily family);
std::string DecodeLenovoLitsPscSetting(uint32_t val);
uint32_t AdjustLenovoCapIdForMode(uint32_t base_id, int raw_mode);
std::string DecodeLenovoIgpuMode(int raw);
std::optional<std::pair<std::string, std::string>> ParseLenovoBiosSetting(const std::string& current_setting);
bool IsLenovoBiosSettingPowerRelated(const std::string& name);
bool IsLenovoBiosSettingPowerLimiting(const std::string& name, const std::string& value);
bool IsLenovoBiosSettingBalanced(const std::string& name, const std::string& value);

// Windows power decoders
std::string DecodeOverlayGuid(const std::string& guid_str);
std::string DecodePlanGuidFallback(const std::string& guid_str);
std::string DecodeBoostMode(uint32_t val);

// NVML clock throttle / event reasons bitmask
constexpr uint64_t kNvmlThrottleGpuIdle               = 0x0000000000000001ULL;
constexpr uint64_t kNvmlThrottleAppsClocks            = 0x0000000000000002ULL;
constexpr uint64_t kNvmlThrottleSwPowerCap            = 0x0000000000000004ULL;
constexpr uint64_t kNvmlThrottleHwSlowdown            = 0x0000000000000008ULL;
constexpr uint64_t kNvmlThrottleSyncBoost             = 0x0000000000000010ULL;
constexpr uint64_t kNvmlThrottleSwThermalSlowdown     = 0x0000000000000020ULL;
constexpr uint64_t kNvmlThrottleHwThermalSlowdown     = 0x0000000000000040ULL;
constexpr uint64_t kNvmlThrottleHwPowerBrakeSlowdown  = 0x0000000000000080ULL;
constexpr uint64_t kNvmlThrottleDisplayClockSetting   = 0x0000000000000100ULL;
constexpr uint64_t kNvmlThrottleBoardLimit            = 0x0000000000000200ULL;
constexpr uint64_t kNvmlThrottleReliability           = 0x0000000000000400ULL;

std::vector<std::string> DecodeNvmlThrottleReasons(uint64_t mask);

// Windows Event Log XML helpers (Kernel-Processor-Power ID 37, Kernel-General ID 12)
std::optional<std::string> ExtractEventXmlTimestampIso(const std::string& xml);
std::optional<int64_t> ParseIsoUtcToEpochSec(const std::string& iso);
std::optional<int64_t> ParseEventXmlTimestampEpochSec(const std::string& xml);
std::optional<int> ParseEvent37DurationSec(const std::string& xml);
std::vector<Event37Record> FilterPostBootEvent37s(
    const std::vector<Event37Record>& event37s,
    const std::vector<int64_t>& boot_timestamps,
    int64_t boot_window_sec = 600);

} // namespace plc
