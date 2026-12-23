#include "probes.h"
#include "wmi_helper.h"
#include "../core/decoders.h"

#include <cstring>

namespace plc::win {

namespace {

constexpr DWORD kAtkAcpiIoctl = 0x0022240C;
constexpr uint32_t kAtkDsts = 0x53545344;

constexpr uint32_t kEpRogPerfMode   = 0x00120075;
constexpr uint32_t kEpVivoPerfMode  = 0x00110019;
constexpr uint32_t kEpChargerMode   = 0x0012006C;
constexpr uint32_t kEpPowerSaving   = 0x00090032;
constexpr uint32_t kEpGpuEcoRog     = 0x00090020;
constexpr uint32_t kEpGpuEcoVivo    = 0x00090120;
constexpr uint32_t kEpCpuFan        = 0x00110013;
constexpr uint32_t kEpGpuFan        = 0x00110014;
constexpr uint32_t kEpTempCpu       = 0x00120094;
constexpr uint32_t kEpTempGpu       = 0x00120097;
constexpr uint32_t kEpPptSpl        = 0x001200A3;
constexpr uint32_t kEpPptSppt       = 0x001200A0;
constexpr uint32_t kEpPptFppt       = 0x001200C1;
constexpr uint32_t kEpPptCpuB0      = 0x001200B0;
constexpr uint32_t kEpPptTotalB1    = 0x001200B1;
constexpr uint32_t kEpGpuBase       = 0x00120099;
constexpr uint32_t kEpGpuAdd        = 0x00120098;
constexpr uint32_t kEpGpuBoost      = 0x001200C0;
constexpr uint32_t kEpCoresCpu      = 0x001200D2;
constexpr uint32_t kEpCoresMax      = 0x001200D3;

class AtkAcpiReader {
public:
    AtkAcpiReader() {
        handle_ = CreateFileW(
            L"\\\\.\\ATKACPI",
            GENERIC_READ | GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE,
            nullptr,
            OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL,
            nullptr);
        if (handle_ == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED) {
            // Try read-only open before reporting access denied.
            handle_ = CreateFileW(
                L"\\\\.\\ATKACPI",
                GENERIC_READ,
                FILE_SHARE_READ | FILE_SHARE_WRITE,
                nullptr,
                OPEN_EXISTING,
                FILE_ATTRIBUTE_NORMAL,
                nullptr);
            if (handle_ == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED) {
                access_denied_ = true;
            }
        }
    }

    ~AtkAcpiReader() {
        if (handle_ != INVALID_HANDLE_VALUE) {
            CloseHandle(handle_);
        }
    }

    bool IsOpen() const { return handle_ != INVALID_HANDLE_VALUE; }
    bool AccessDenied() const { return access_denied_; }

    std::optional<int> ReadDsts(uint32_t device_id) const {
        if (handle_ == INVALID_HANDLE_VALUE) return std::nullopt;
        uint8_t in_buf[16]{};
        uint8_t out_buf[16]{};
        uint32_t arg_len = 8;
        std::memcpy(in_buf + 0, &kAtkDsts, 4);
        std::memcpy(in_buf + 4, &arg_len, 4);
        std::memcpy(in_buf + 8, &device_id, 4);

        DWORD bytes_ret = 0;
        BOOL ok = DeviceIoControl(
            handle_,
            kAtkAcpiIoctl,
            in_buf,
            sizeof(in_buf),
            out_buf,
            sizeof(out_buf),
            &bytes_ret,
            nullptr);
        if (!ok || bytes_ret < 4) {
            return std::nullopt;
        }
        uint32_t raw = 0;
        std::memcpy(&raw, out_buf, 4);
        return DecodeAsusDsts(raw);
    }

private:
    HANDLE handle_ = INVALID_HANDLE_VALUE;
    bool access_denied_ = false;
};

std::optional<int> FilterRange(std::optional<int> val, int min_v, int max_v) {
    if (!val.has_value()) return std::nullopt;
    if (*val < min_v || *val > max_v) return std::nullopt;
    return val;
}

std::optional<int> ReadDstsWmi(WmiConnection& wmi, uint32_t device_id, bool& denied) {
    auto r = wmi.ExecInstanceMethodUint32In(
        L"AsusAtkWmi_WMNB",
        L"DSTS",
        L"Device_ID",
        device_id,
        L"device_status");
    if (r.denied()) {
        denied = true;
        return std::nullopt;
    }
    if (!r.ok()) {
        r = wmi.ExecInstanceMethodUint32In(
            L"AsusAtkWmi_WMNB",
            L"DSTS",
            L"Device_ID",
            device_id,
            L"result");
        if (r.denied()) {
            denied = true;
            return std::nullopt;
        }
        if (!r.ok()) return std::nullopt;
    }
    return DecodeAsusDsts(static_cast<uint32_t>(r.value));
}

} // namespace

AsusProbeData CollectAsusProbeData(OemBrand brand) {
    AsusProbeData data;

    if (brand == OemBrand::Asus) {
        data.services_running.armoury_crate_svc =
            IsServiceRunning(L"ArmouryCrateControlInterface") ||
            IsServiceRunning(L"ArmouryCrateService");
        data.services_running.asus_optimization_svc = IsServiceRunning(L"ASUSOptimization");
        data.services_running.asus_system_analysis_svc = IsServiceRunning(L"ASUSSystemAnalysis");
        data.services_running.intel_ipf_svc = IsServiceRunning(L"ipfsvc");
        data.services_running.intel_dptf_svc = IsServiceRunning(L"esif_uf");
    }

    AtkAcpiReader acpi;
    bool using_wmi = false;
    bool wmi_denied = false;
    ComInitializer com;
    WmiConnection wmi;

    if (acpi.IsOpen()) {
        data.atkacpi_connected = true;
    } else if (brand == OemBrand::Asus) {
        if (acpi.AccessDenied()) {
            data.access_denied = true;
        }
        // Try read-only WMI fallback (AsusAtkWmi_WMNB)
        if (com.ok()) {
            auto st = wmi.Connect(L"root\\WMI");
            if (st == WmiStatus::Ok) {
                auto test = ReadDstsWmi(wmi, kEpRogPerfMode, wmi_denied);
                if (!test.has_value() && !wmi_denied) {
                    test = ReadDstsWmi(wmi, kEpVivoPerfMode, wmi_denied);
                }
                if (test.has_value()) {
                    using_wmi = true;
                    data.wmi_fallback_used = true;
                    data.access_denied = false;
                } else if (wmi_denied) {
                    data.access_denied = true;
                }
            } else if (st == WmiStatus::AccessDenied) {
                data.access_denied = true;
            }
        }
    }

    if (!data.atkacpi_connected && !using_wmi) {
        return data;
    }

    auto read_ep = [&](uint32_t ep) -> std::optional<int> {
        if (data.atkacpi_connected) return acpi.ReadDsts(ep);
        return ReadDstsWmi(wmi, ep, wmi_denied);
    };

    data.rog_perf_mode_raw = FilterRange(read_ep(kEpRogPerfMode), 0, 10);
    data.vivo_perf_mode_raw = FilterRange(read_ep(kEpVivoPerfMode), 0, 10);
    data.charger_mode_raw = FilterRange(read_ep(kEpChargerMode), 0, 16);
    data.power_saving_raw = FilterRange(read_ep(kEpPowerSaving), 0, 1);

    auto eco = read_ep(kEpGpuEcoRog);
    if (!eco.has_value()) eco = read_ep(kEpGpuEcoVivo);
    data.gpu_eco_raw = FilterRange(eco, 0, 1);

    data.ppt_spl_w = FilterRange(read_ep(kEpPptSpl), 5, 250);
    data.ppt_sppt_w = FilterRange(read_ep(kEpPptSppt), 5, 250);
    data.ppt_fppt_w = FilterRange(read_ep(kEpPptFppt), 5, 250);
    data.ppt_cpu_b0_w = FilterRange(read_ep(kEpPptCpuB0), 5, 250);
    data.ppt_total_b1_w = FilterRange(read_ep(kEpPptTotalB1), 5, 250);

    data.gpu_base_w = FilterRange(read_ep(kEpGpuBase), 15, 250);
    data.gpu_add_w = FilterRange(read_ep(kEpGpuAdd), 0, 100);
    data.gpu_boost_w = FilterRange(read_ep(kEpGpuBoost), 0, 50);

    data.cpu_temp_c = FilterRange(read_ep(kEpTempCpu), 5, 125);
    data.gpu_temp_c = FilterRange(read_ep(kEpTempGpu), 5, 125);
    data.cpu_fan_rpm = FilterRange(read_ep(kEpCpuFan), 0, 120);
    data.gpu_fan_rpm = FilterRange(read_ep(kEpGpuFan), 0, 120);

    if (auto c = read_ep(kEpCoresCpu)) {
        auto [e_cores, p_cores] = DecodeAsusCores(*c);
        if (p_cores >= 1 && p_cores <= 32 && e_cores >= 0 && e_cores <= 32) {
            data.active_e_cores = e_cores;
            data.active_p_cores = p_cores;
        }
    }
    if (auto m = read_ep(kEpCoresMax)) {
        auto [e_max, p_max] = DecodeAsusCores(*m);
        if (p_max >= 1 && p_max <= 32 && e_max >= 0 && e_max <= 32) {
            data.max_e_cores = e_max;
            data.max_p_cores = p_max;
        }
    }

    if (wmi_denied) {
        data.access_denied = true;
    }
    return data;
}

std::optional<double> ReadQuickOemCpuTempC(OemBrand brand) {
    if (brand == OemBrand::Asus) {
        AtkAcpiReader acpi;
        if (acpi.IsOpen()) {
            auto t = FilterRange(acpi.ReadDsts(kEpTempCpu), 5, 125);
            if (t.has_value()) return static_cast<double>(*t);
        }
        return std::nullopt;
    }
    if (brand == OemBrand::Lenovo) {
        ComInitializer com;
        if (!com.ok()) return std::nullopt;
        WmiConnection wmi;
        if (wmi.Connect(L"root\\WMI") != WmiStatus::Ok) return std::nullopt;
        auto r = wmi.ExecInstanceMethodNoArgs(L"LENOVO_GAMEZONE_DATA", L"GetCPUTemp", L"Data");
        if (r.ok() && r.value >= 5 && r.value <= 125) {
            return static_cast<double>(r.value);
        }
    }
    return std::nullopt;
}

} // namespace plc::win
