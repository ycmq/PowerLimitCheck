#include "probes.h"
#include "wmi_helper.h"
#include "../core/decoders.h"

#include <vector>

namespace plc::win {

namespace {

constexpr uint32_t kCapCpuShortTerm   = 0x0101FF00;
constexpr uint32_t kCapCpuLongTerm    = 0x0102FF00;
constexpr uint32_t kCapCpuPeak        = 0x0103FF00;
constexpr uint32_t kCapCpuTempLimit   = 0x0104FF00;
constexpr uint32_t kCapCpuCrossLoad   = 0x0106FF00;
constexpr uint32_t kCapGpuPowerBoost  = 0x0201FF00;
constexpr uint32_t kCapGpuCtgp        = 0x0202FF00;
constexpr uint32_t kCapGpuTempLimit   = 0x0203FF00;

struct CapRow {
    uint32_t id = 0;
    int default_val = -1;
    int max_val = -1;
};

bool ProbeEnergyDrvReadOnly() {
    HANDLE h = CreateFileW(
        L"\\\\.\\EnergyDrv",
        0, // Zero-access existence probe only — never send mutating IOCTLs.
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        CloseHandle(h);
        return true;
    }
    return GetLastError() == ERROR_ACCESS_DENIED;
}

std::optional<int> FilterPlausible(int64_t val, int min_v, int max_v) {
    if (val < min_v || val > max_v) return std::nullopt;
    return static_cast<int>(val);
}

void PopulateCapDefaults(
    const std::vector<CapRow>& rows,
    uint32_t base_id,
    std::optional<int> active_mode_raw,
    PowerLimitSpec& spec) {
    const uint32_t perf_id = AdjustLenovoCapIdForMode(base_id, 3);
    const std::optional<uint32_t> active_id =
        active_mode_raw.has_value()
            ? std::optional<uint32_t>(AdjustLenovoCapIdForMode(base_id, *active_mode_raw))
            : std::nullopt;

    for (const auto& r : rows) {
        if (r.id == perf_id) {
            if (r.default_val > 0) spec.perf_mode_default = r.default_val;
            if (r.max_val > 0) spec.max_value = r.max_val;
        }
        if (active_id.has_value() && r.id == *active_id) {
            if (r.default_val > 0) spec.active_mode_default = r.default_val;
            if (!spec.max_value.has_value() && r.max_val > 0) spec.max_value = r.max_val;
        }
        if (r.id == base_id && !spec.max_value.has_value() && r.max_val > 0) {
            spec.max_value = r.max_val;
        }
    }
}

void ReadV1PowerLimits(WmiConnection& wmi, LenovoProbeData& data) {
    // Fallback V1: LENOVO_DEFAULT_VALUE_IN_DIFFERENT_MODE_DATA (exact MOF spellings with Lenovo typos!)
    auto def_objs = wmi.QueryObjects(L"SELECT * FROM LENOVO_DEFAULT_VALUE_IN_DIFFERENT_MODE_DATA");
    if (def_objs.denied()) {
        data.access_denied = true;
    } else if (def_objs.ok()) {
        data.v1_method_available = true;
        for (auto* obj : def_objs.value) {
            auto mode_opt = WmiConnection::GetIntProp(obj, L"mode");
            if (!mode_opt.has_value()) continue;
            int mode = static_cast<int>(*mode_opt);
            bool is_perf = (mode == 3);
            bool is_active = data.smart_fan_mode_raw.has_value() && (mode == *data.smart_fan_mode_raw);
            if (!is_perf && !is_active) continue;

            auto assign = [&](PowerLimitSpec& spec, const wchar_t* prop) {
                if (auto v = WmiConnection::GetIntProp(obj, prop); v.has_value() && *v > 0) {
                    if (is_perf && !spec.perf_mode_default.has_value()) spec.perf_mode_default = static_cast<int>(*v);
                    if (is_active && !spec.active_mode_default.has_value()) spec.active_mode_default = static_cast<int>(*v);
                }
            };

            // Note exact Lenovo MOF typos: "Powerlimit", "Temperatue"
            assign(data.cpu_pl1_spl,    L"DefaultLongTermPowerlimit");
            assign(data.cpu_pl2_sppt,   L"DefaultShortTermPowerlimit");
            assign(data.cpu_fppt,       L"DefaultPeakPowerLimit");
            assign(data.cpu_cross_load, L"DefaultCpuCrossLoading");
            assign(data.cpu_temp_limit, L"DefaultTemperatueControl");
            assign(data.gpu_ppab_boost, L"Default_PPAB_Powerlimit");
            assign(data.gpu_ctgp,       L"Default_cTGP_Powerlimit");
            assign(data.gpu_temp_limit, L"DefaultTemperatueLimit");
        }
    }
    WmiConnection::ReleaseObjects(def_objs.value);

    // Read current values from LENOVO_CPU_METHOD / LENOVO_GPU_METHOD if not already populated
    auto read_v1_cur = [&](const wchar_t* cls, const wchar_t* method, const wchar_t* out_param, PowerLimitSpec& spec) {
        if (spec.cur.has_value()) return;
        auto r = wmi.ExecInstanceMethodNoArgs(cls, method, out_param);
        if (r.denied()) data.access_denied = true;
        else if (r.ok() && r.value > 0 && r.value < 500) {
            data.v1_method_available = true;
            spec.cur = static_cast<int>(r.value);
        }
    };

    read_v1_cur(L"LENOVO_CPU_METHOD", L"CPU_Get_LongTerm_PowerLimit",    L"CurrentLongTerm_PowerLimit",  data.cpu_pl1_spl);
    read_v1_cur(L"LENOVO_CPU_METHOD", L"CPU_Get_ShortTerm_PowerLimit",   L"CurrentShortTerm_PowerLimit", data.cpu_pl2_sppt);
    read_v1_cur(L"LENOVO_CPU_METHOD", L"CPU_Get_Peak_PowerLimit",        L"CurrentPeakPowerLimit",       data.cpu_fppt);
    read_v1_cur(L"LENOVO_CPU_METHOD", L"CPU_Get_Cross_Loading_PowerLimit", L"CurrentCpuCrossLoading",    data.cpu_cross_load);
    read_v1_cur(L"LENOVO_CPU_METHOD", L"CPU_Get_Temperature_Control",    L"CurrentTemperatueControl",    data.cpu_temp_limit);
    read_v1_cur(L"LENOVO_GPU_METHOD", L"GPU_Get_cTGP_PowerLimit",        L"Current_cTGP_PowerLimit",     data.gpu_ctgp);
    read_v1_cur(L"LENOVO_GPU_METHOD", L"GPU_Get_PPAB_PowerLimit",        L"CurrentPPAB_PowerLimit",      data.gpu_ppab_boost);
    read_v1_cur(L"LENOVO_GPU_METHOD", L"GPU_Get_Temperature_Limit",      L"CurrentTemperatueLimit",      data.gpu_temp_limit);
}

} // namespace

LenovoProbeData CollectLenovoProbeData(OemBrand brand) {
    LenovoProbeData data;

    if (brand == OemBrand::Lenovo) {
        data.services_running.lits_svc = IsServiceRunning(L"LITSSVC");
        data.services_running.vantage_svc =
            IsServiceRunning(L"LenovoVantageService") ||
            IsServiceRunning(L"CommercialVantageService");
        data.services_running.imcontroller_svc = IsServiceRunning(L"ImControllerService");
        data.services_running.pm_svc =
            IsServiceRunning(L"IBMPMSVC") ||
            IsServiceRunning(L"LenovoPMService") ||
            IsServiceRunning(L"LenovoPowerManagementService");
        data.services_running.intel_ipf_svc = IsServiceRunning(L"ipfsvc");
        data.services_running.intel_dptf_svc = IsServiceRunning(L"esif_uf");
        data.energy_drv_present = ProbeEnergyDrvReadOnly();

        // ThinkPad / ThinkBook Lenovo Intelligent Thermal Solution (LITSSVC) registry telemetry
        constexpr const wchar_t* kLitsPscKey = L"SYSTEM\\CurrentControlSet\\Services\\LITSSVC\\IC\\PSC";
        constexpr const wchar_t* kLitsCfgKey = L"SYSTEM\\CurrentControlSet\\Services\\LITSSVC\\IC\\CONFIG";
        data.lits_key_present = RegKeyExists(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Services\\LITSSVC\\IC");
        data.lits_psc_current_setting = ReadRegDword(HKEY_LOCAL_MACHINE, kLitsPscKey, L"CurrentSetting");
        data.lits_msc_flag = ReadRegDword(HKEY_LOCAL_MACHINE, kLitsCfgKey, L"MSC");
    }

    ComInitializer com;
    if (!com.ok()) return data;

    WmiConnection wmi;
    WmiStatus conn_st = wmi.Connect(L"root\\WMI");
    if (conn_st == WmiStatus::AccessDenied) {
        if (brand == OemBrand::Lenovo) data.access_denied = true;
        return data;
    }
    if (conn_st != WmiStatus::Ok) {
        return data;
    }

    // 1. Probe LENOVO_GAMEZONE_DATA (Legion, LOQ, IdeaPad Gaming)
    auto gz_test = wmi.QueryObjects(L"SELECT InstanceName FROM LENOVO_GAMEZONE_DATA");
    if (gz_test.denied()) {
        data.access_denied = true;
    } else if (gz_test.ok()) {
        data.gamezone_available = true;
    }
    WmiConnection::ReleaseObjects(gz_test.value);

    if (data.gamezone_available) {
        auto call_gz = [&](const wchar_t* method) -> WmiResult<int64_t> {
            auto r = wmi.ExecInstanceMethodNoArgs(L"LENOVO_GAMEZONE_DATA", method, L"Data");
            if (r.denied()) data.access_denied = true;
            return r;
        };

        if (auto r = call_gz(L"IsSupportSmartFan"); r.ok()) {
            data.smart_fan_supported = (r.value > 0);
        }
        if (auto r = call_gz(L"GetSmartFanMode"); r.ok()) {
            data.smart_fan_mode_raw = static_cast<int>(r.value);
        }
        if (auto r = call_gz(L"GetThermalMode"); r.ok()) {
            data.real_thermal_mode_raw = static_cast<int>(r.value);
        }
        if (auto r = call_gz(L"IsACFitForOC"); r.ok()) {
            data.ac_fit_for_oc = static_cast<int>(r.value);
        }
        if (auto r = call_gz(L"GetPowerChargeMode"); r.ok()) {
            data.power_charge_mode = static_cast<int>(r.value);
        }
        if (auto r = call_gz(L"GetIGPUModeStatus"); r.ok()) {
            data.igpu_mode_raw = static_cast<int>(r.value);
        }
        if (auto r = call_gz(L"GetCPUTemp"); r.ok()) {
            data.cpu_temp_c = FilterPlausible(r.value, 5, 125);
        }
        if (auto r = call_gz(L"GetGPUTemp"); r.ok()) {
            data.gpu_temp_c = FilterPlausible(r.value, 5, 125);
        }
    }

    // Only run heavier Lenovo queries if brand is Lenovo or GameZone was present
    if (brand != OemBrand::Lenovo && !data.gamezone_available) {
        return data;
    }

    // 2. Newer V2/V3: LENOVO_CAPABILITY_DATA_01 + LENOVO_OTHER_METHOD.GetFeatureValue
    std::vector<CapRow> cap_rows;
    auto cap_objs = wmi.QueryObjects(L"SELECT IDs, DefaultValue, MaxValue FROM LENOVO_CAPABILITY_DATA_01");
    if (cap_objs.denied()) {
        data.access_denied = true;
    } else if (cap_objs.ok()) {
        for (auto* obj : cap_objs.value) {
            auto id_v = WmiConnection::GetIntProp(obj, L"IDs");
            if (!id_v.has_value()) continue;
            CapRow row;
            row.id = static_cast<uint32_t>(*id_v);
            row.default_val = static_cast<int>(WmiConnection::GetIntProp(obj, L"DefaultValue").value_or(-1));
            row.max_val = static_cast<int>(WmiConnection::GetIntProp(obj, L"MaxValue").value_or(-1));
            cap_rows.push_back(row);
        }
    }
    WmiConnection::ReleaseObjects(cap_objs.value);

    if (!cap_rows.empty()) {
        PopulateCapDefaults(cap_rows, kCapCpuLongTerm,   data.smart_fan_mode_raw, data.cpu_pl1_spl);
        PopulateCapDefaults(cap_rows, kCapCpuShortTerm,  data.smart_fan_mode_raw, data.cpu_pl2_sppt);
        PopulateCapDefaults(cap_rows, kCapCpuPeak,       data.smart_fan_mode_raw, data.cpu_fppt);
        PopulateCapDefaults(cap_rows, kCapCpuCrossLoad,  data.smart_fan_mode_raw, data.cpu_cross_load);
        PopulateCapDefaults(cap_rows, kCapCpuTempLimit,  data.smart_fan_mode_raw, data.cpu_temp_limit);
        PopulateCapDefaults(cap_rows, kCapGpuCtgp,       data.smart_fan_mode_raw, data.gpu_ctgp);
        PopulateCapDefaults(cap_rows, kCapGpuPowerBoost, data.smart_fan_mode_raw, data.gpu_ppab_boost);
        PopulateCapDefaults(cap_rows, kCapGpuTempLimit,  data.smart_fan_mode_raw, data.gpu_temp_limit);
    }

    auto om_test = wmi.QueryObjects(L"SELECT InstanceName FROM LENOVO_OTHER_METHOD");
    if (om_test.denied()) {
        data.access_denied = true;
    } else if (om_test.ok()) {
        data.other_method_available = true;
    }
    WmiConnection::ReleaseObjects(om_test.value);

    if (data.other_method_available) {
        auto read_feat = [&](uint32_t cap_id, PowerLimitSpec& spec, int min_v, int max_v) {
            auto r = wmi.ExecInstanceMethodUint32In(
                L"LENOVO_OTHER_METHOD",
                L"GetFeatureValue",
                L"IDs",
                cap_id,
                L"Value");
            if (r.denied()) {
                data.access_denied = true;
                return;
            }
            if (r.ok()) {
                spec.cur = FilterPlausible(r.value, min_v, max_v);
            }
        };

        read_feat(kCapCpuLongTerm,   data.cpu_pl1_spl,    5, 300);
        read_feat(kCapCpuShortTerm,  data.cpu_pl2_sppt,   5, 350);
        read_feat(kCapCpuPeak,       data.cpu_fppt,       5, 400);
        read_feat(kCapCpuCrossLoad,  data.cpu_cross_load, 5, 300);
        read_feat(kCapCpuTempLimit,  data.cpu_temp_limit, 40, 120);
        read_feat(kCapGpuCtgp,       data.gpu_ctgp,       10, 250);
        read_feat(kCapGpuPowerBoost, data.gpu_ppab_boost, 1, 60);
        read_feat(kCapGpuTempLimit,  data.gpu_temp_limit, 50, 105);
    }

    // 3. Fallback V1 if V2/V3 did not populate baseline defaults or current limits
    if (!data.cpu_pl1_spl.has_any() && !data.cpu_pl2_sppt.has_any()) {
        ReadV1PowerLimits(wmi, data);
    }

    // 4. ThinkPad / ThinkBook BIOS settings
    auto bios_objs = wmi.QueryObjects(L"SELECT CurrentSetting FROM Lenovo_BiosSetting");
    if (bios_objs.denied()) {
        data.access_denied = true;
    } else if (bios_objs.ok()) {
        for (auto* obj : bios_objs.value) {
            auto cs = WmiConnection::GetStringProp(obj, L"CurrentSetting");
            if (!cs.has_value()) continue;
            auto parsed = ParseLenovoBiosSetting(*cs);
            if (!parsed.has_value()) continue;
            if (IsLenovoBiosSettingPowerRelated(parsed->first) ||
                IsLenovoBiosSettingPowerLimiting(parsed->first, parsed->second)) {
                data.bios_settings.push_back(*parsed);
            }
        }
    }
    WmiConnection::ReleaseObjects(bios_objs.value);

    return data;
}

} // namespace plc::win
