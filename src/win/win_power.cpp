#include "probes.h"
#include "win_common.h"
#include "../core/decoders.h"

#include <powrprof.h>

#include <algorithm>
#include <vector>

namespace plc::win {

namespace {

// PROCESSOR_POWER_INFORMATION is omitted from standard Windows headers.
struct ProcessorPowerInfo {
    ULONG Number;
    ULONG MaxMhz;
    ULONG CurrentMhz;
    ULONG MhzLimit;
    ULONG MaxIdleState;
    ULONG CurrentIdleState;
};

using CallNtPowerInformationFn = LONG(WINAPI*)(
    POWER_INFORMATION_LEVEL InformationLevel,
    PVOID InputBuffer,
    ULONG InputBufferLength,
    PVOID OutputBuffer,
    ULONG OutputBufferLength);

using PowerOverlayGetFn = DWORD(WINAPI*)(GUID* OverlaySchemeGuid);

constexpr GUID kSubProcessor = {
    0x54533251, 0x82be, 0x4824, {0x96, 0xc1, 0x47, 0xb6, 0x0b, 0x74, 0x0d, 0x00}
};
constexpr GUID kProcThrottleMax = {
    0xbc5038f7, 0x23e0, 0x4960, {0x96, 0xda, 0x33, 0xab, 0xaf, 0x59, 0x35, 0xec}
};
constexpr GUID kProcThrottleMaxHetero = {
    0xbc5038f7, 0x23e0, 0x4960, {0x96, 0xda, 0x33, 0xab, 0xaf, 0x59, 0x35, 0xed}
};
constexpr GUID kPerfBoostMode = {
    0xbe337238, 0x0d82, 0x4146, {0xa9, 0x60, 0x4f, 0x37, 0x49, 0xd4, 0x70, 0xc7}
};
constexpr GUID kProcFreqMax = {
    0x75b0ae3f, 0xbce0, 0x45a7, {0x8c, 0x89, 0xc9, 0x61, 0x1c, 0x25, 0xe1, 0x00}
};
constexpr GUID kPerfEpp = {
    0x36687f9e, 0xe3a5, 0x4dbf, {0xb1, 0xdc, 0x15, 0xeb, 0x38, 0x1c, 0x68, 0x63}
};
constexpr GUID kSysCoolPol = {
    0x94d3a615, 0xa899, 0x4ac5, {0xae, 0x2b, 0xe4, 0xd8, 0xf6, 0x34, 0x36, 0x7f}
};

std::optional<uint32_t> ReadPowerIndex(const GUID& scheme, const GUID& setting, bool ac) {
    DWORD value = 0;
    DWORD rc = ac
                   ? PowerReadACValueIndex(nullptr, &scheme, &kSubProcessor, &setting, &value)
                   : PowerReadDCValueIndex(nullptr, &scheme, &kSubProcessor, &setting, &value);
    if (rc != ERROR_SUCCESS) return std::nullopt;
    return static_cast<uint32_t>(value);
}

std::string ReadPlanFriendlyName(const GUID& scheme) {
    DWORD size = 0;
    DWORD rc = PowerReadFriendlyName(nullptr, &scheme, nullptr, nullptr, nullptr, &size);
    if (rc != ERROR_SUCCESS && rc != ERROR_MORE_DATA) return {};
    if (size == 0 || size > 65536) return {};
    std::vector<BYTE> buf(size + 2, 0);
    rc = PowerReadFriendlyName(nullptr, &scheme, nullptr, nullptr, buf.data(), &size);
    if (rc != ERROR_SUCCESS) return {};
    return WidePtrToUtf8(reinterpret_cast<const wchar_t*>(buf.data()));
}

} // namespace

bool ReadProcessorMhzLimitStatus(
    std::optional<uint32_t>& max_mhz,
    std::optional<uint32_t>& min_limit,
    std::optional<uint32_t>& max_limit,
    bool& any_capped) {
    max_mhz.reset();
    min_limit.reset();
    max_limit.reset();
    any_capped = false;

    HMODULE powrprof = LoadSystemDll(L"powrprof.dll");
    if (!powrprof) return false;
    auto fn = GetDllProc<CallNtPowerInformationFn>(powrprof, "CallNtPowerInformation");
    if (!fn) {
        FreeLibrary(powrprof);
        return false;
    }

    DWORD count = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    if (count == 0) {
        SYSTEM_INFO si{};
        GetSystemInfo(&si);
        count = si.dwNumberOfProcessors;
    }
    if (count == 0) count = 1;

    std::vector<ProcessorPowerInfo> infos(count);
    LONG status = fn(
        ProcessorInformation,
        nullptr,
        0,
        infos.data(),
        static_cast<ULONG>(infos.size() * sizeof(ProcessorPowerInfo)));
    FreeLibrary(powrprof);

    if (status != 0) return false;

    uint32_t best_max = 0;
    uint32_t lowest_limit = UINT32_MAX;
    uint32_t highest_limit = 0;
    for (const auto& info : infos) {
        if (info.MaxMhz > best_max) best_max = info.MaxMhz;
        if (info.MhzLimit < lowest_limit) lowest_limit = info.MhzLimit;
        if (info.MhzLimit > highest_limit) highest_limit = info.MhzLimit;
        if (info.MaxMhz > 0 && info.MhzLimit > 0 &&
            static_cast<double>(info.MhzLimit) < static_cast<double>(info.MaxMhz) * 0.95) {
            any_capped = true;
        }
    }

    if (best_max > 0) max_mhz = best_max;
    if (lowest_limit != UINT32_MAX) min_limit = lowest_limit;
    if (highest_limit > 0) max_limit = highest_limit;
    return true;
}

WindowsPowerSnapshot CollectWindowsPowerSnapshot() {
    WindowsPowerSnapshot snap;

    // 1. System power status (AC/DC, Battery %, Energy Saver)
    SYSTEM_POWER_STATUS sps{};
    if (GetSystemPowerStatus(&sps)) {
        snap.query_ok = true;
        if (sps.ACLineStatus == 0) snap.ac_online = false;
        else if (sps.ACLineStatus == 1) snap.ac_online = true;

        if (sps.BatteryLifePercent <= 100) {
            snap.battery_percent = static_cast<int>(sps.BatteryLifePercent);
        }
        snap.energy_saver_active = (sps.SystemStatusFlag == 1);
    }

    const bool use_ac = snap.ac_online.value_or(true);

    // 2. Active power scheme + processor policy values
    GUID* active_guid = nullptr;
    if (PowerGetActiveScheme(nullptr, &active_guid) == ERROR_SUCCESS && active_guid) {
        snap.query_ok = true;
        snap.active_plan_guid = GuidToString(*active_guid);
        snap.active_plan_name = ReadPlanFriendlyName(*active_guid);
        if (snap.active_plan_name.empty()) {
            snap.active_plan_name = DecodePlanGuidFallback(snap.active_plan_guid);
        }

        snap.proc_throttle_max_pct = ReadPowerIndex(*active_guid, kProcThrottleMax, use_ac);
        snap.proc_throttle_max_hetero_pct = ReadPowerIndex(*active_guid, kProcThrottleMaxHetero, use_ac);
        snap.boost_mode = ReadPowerIndex(*active_guid, kPerfBoostMode, use_ac);
        snap.max_freq_mhz = ReadPowerIndex(*active_guid, kProcFreqMax, use_ac);
        snap.epp_value = ReadPowerIndex(*active_guid, kPerfEpp, use_ac);
        snap.cooling_policy_active = ReadPowerIndex(*active_guid, kSysCoolPol, use_ac);
        LocalFree(active_guid);
    }

    // 3. Undocumented Windows power mode overlay (dynamically loaded from System32)
    HMODULE powrprof = LoadSystemDll(L"powrprof.dll");
    if (powrprof) {
        auto get_eff = GetDllProc<PowerOverlayGetFn>(powrprof, "PowerGetEffectiveOverlayScheme");
        auto get_act = GetDllProc<PowerOverlayGetFn>(powrprof, "PowerGetActualOverlayScheme");
        GUID eff{};
        if (get_eff && get_eff(&eff) == ERROR_SUCCESS) {
            snap.effective_overlay_guid = GuidToString(eff);
            snap.effective_overlay_name = DecodeOverlayGuid(snap.effective_overlay_guid);
        }
        GUID act{};
        if (get_act && get_act(&act) == ERROR_SUCCESS) {
            snap.actual_overlay_guid = GuidToString(act);
        }
        FreeLibrary(powrprof);
    }

    // Registry fallback for overlay GUID if API wasn't available
    if (snap.effective_overlay_guid.empty()) {
        const wchar_t* reg_val = use_ac
                                     ? L"ActiveOverlayAcPowerScheme"
                                     : L"ActiveOverlayDcPowerScheme";
        if (auto g = ReadRegString(
                HKEY_LOCAL_MACHINE,
                L"SYSTEM\\CurrentControlSet\\Control\\Power\\User\\PowerSchemes",
                reg_val)) {
            snap.effective_overlay_guid = NormalizeGuid(*g);
            snap.effective_overlay_name = DecodeOverlayGuid(snap.effective_overlay_guid);
        }
    }

    // 4. CallNtPowerInformation(ProcessorInformation) MhzLimit check
    if (ReadProcessorMhzLimitStatus(
            snap.proc_info_max_mhz,
            snap.proc_info_min_mhz_limit,
            snap.proc_info_max_mhz_limit,
            snap.any_core_mhz_capped)) {
        snap.query_ok = true;
    }

    // 5. PDH snapshot (prime + 300ms wait + sample)
    PdhSampler pdh;
    if (pdh.IsOk()) {
        pdh.CollectPrimingSample();
        Sleep(300);
        auto ps = pdh.ReadSample();
        snap.pdh_ok = true;
        snap.processor_freq_mhz = ps.processor_freq_mhz;
        snap.pct_processor_performance = ps.pct_processor_performance;
        snap.effective_mhz = ps.effective_mhz;
        snap.pct_performance_limit = ps.pct_performance_limit;
        snap.perf_limit_flags = ps.perf_limit_flags;
        snap.pct_processor_utility = ps.pct_processor_utility;
        snap.thermal_zone_min_passive_limit = ps.thermal_zone_min_passive_limit;
        snap.thermal_zone_throttle_reasons = ps.thermal_zone_throttle_reasons;
        snap.thermal_zone_max_temp_c = ps.thermal_zone_max_temp_c;
    }

    return snap;
}

} // namespace plc::win
