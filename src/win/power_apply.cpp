#include "power_apply.h"
#include "win_common.h"
#include "wmi_helper.h"
#include "../core/decoders.h"

#include <powrprof.h>

#include <cstring>
#include <sstream>

namespace plc::win {

namespace {

using PowerSetActiveOverlaySchemeFn = DWORD(WINAPI*)(GUID OverlaySchemeGuid);

constexpr GUID kPlanBalanced = {
    0x381b4222, 0xf694, 0x41f0, {0x96, 0x85, 0xff, 0x5b, 0xb2, 0x60, 0xdf, 0x2e}
};
constexpr GUID kOverlayBestPerformance = {
    0xded574b5, 0x45a0, 0x4f42, {0x87, 0x37, 0x46, 0x34, 0x5c, 0x09, 0xc2, 0x38}
};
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
constexpr GUID kSysCoolPol = {
    0x94d3a615, 0xa899, 0x4ac5, {0xae, 0x2b, 0xe4, 0xd8, 0xf6, 0x34, 0x36, 0x7f}
};

constexpr DWORD kAtkAcpiIoctl = 0x0022240C;
constexpr uint32_t kAtkDsts = 0x53545344;
constexpr uint32_t kAtkDevs = 0x53564544;
constexpr uint32_t kEpRogPerfMode  = 0x00120075;
constexpr uint32_t kEpVivoPerfMode = 0x00110019;

constexpr DWORD kIoctlEnergySettings = 0x831020E8;
constexpr uint32_t kEnergyDrvPerfPreset = 0x0012B001;

ApplyActionResult ApplyWindowsPowerLayer() {
    ApplyActionResult res;
    res.layer = "Windows Power Plan & Overlay";
    res.attempted = true;

    std::vector<std::string> ok_steps;
    std::vector<std::string> err_steps;

    // 1. Switch to default Balanced plan so Windows 11 Power Mode overlay + Lenovo LITSSVC couple properly.
    DWORD plan_rc = PowerSetActiveScheme(nullptr, &kPlanBalanced);
    GUID target_scheme = kPlanBalanced;
    if (plan_rc == ERROR_SUCCESS) {
        ok_steps.push_back("Base plan -> Balanced");
    } else {
        GUID* active = nullptr;
        if (PowerGetActiveScheme(nullptr, &active) == ERROR_SUCCESS && active) {
            target_scheme = *active;
            LocalFree(active);
        }
        err_steps.push_back("Could not switch base plan to Balanced (err " + std::to_string(plan_rc) + ")");
    }

    // 2. Set Windows Power Mode overlay to Best Performance.
    HMODULE powrprof = LoadSystemDll(L"powrprof.dll");
    if (powrprof) {
        auto set_overlay = GetDllProc<PowerSetActiveOverlaySchemeFn>(powrprof, "PowerSetActiveOverlayScheme");
        if (set_overlay) {
            DWORD ov_rc = set_overlay(kOverlayBestPerformance);
            if (ov_rc == ERROR_SUCCESS) {
                ok_steps.push_back("Power Mode overlay -> Best Performance");
            } else {
                err_steps.push_back("Overlay set failed (err " + std::to_string(ov_rc) + ")");
            }
        } else {
            err_steps.push_back("PowerSetActiveOverlayScheme unavailable");
        }
        FreeLibrary(powrprof);
    }

    // 3. Ensure unconstrained AC processor policy on the active scheme.
    auto write_ac = [&](const GUID& setting, DWORD val, const char* label, bool required) {
        DWORD rc = PowerWriteACValueIndex(nullptr, &target_scheme, &kSubProcessor, &setting, val);
        if (rc == ERROR_SUCCESS) {
            ok_steps.push_back(label);
        } else if (rc == ERROR_ACCESS_DENIED) {
            res.access_denied = true;
            err_steps.push_back(std::string(label) + " (Access Denied)");
        } else if (required) {
            err_steps.push_back(std::string(label) + " failed (err " + std::to_string(rc) + ")");
        }
    };

    write_ac(kProcThrottleMax,       100, "Max CPU State=100%", true);
    write_ac(kProcThrottleMaxHetero, 100, "P-Core Max State=100%", false);
    write_ac(kProcFreqMax,           0,   "Max Freq=Unlimited", true);
    write_ac(kPerfBoostMode,         2,   "Boost=Aggressive", true);
    write_ac(kSysCoolPol,            1,   "Cooling=Active", true);

    // Re-activate scheme so written AC indices take effect immediately.
    PowerSetActiveScheme(nullptr, &target_scheme);

    res.succeeded = !ok_steps.empty();
    std::ostringstream detail;
    for (size_t i = 0; i < ok_steps.size(); ++i) {
        if (i > 0) detail << ", ";
        detail << ok_steps[i];
    }
    if (!err_steps.empty()) {
        if (!ok_steps.empty()) detail << " | Notes: ";
        for (size_t i = 0; i < err_steps.size(); ++i) {
            if (i > 0) detail << "; ";
            detail << err_steps[i];
        }
    }
    res.detail = detail.str();
    return res;
}

ApplyActionResult ApplyLenovoOemLayer(LenovoFamily family) {
    ApplyActionResult res;
    res.layer = "Lenovo Firmware Mode";
    res.attempted = true;

    ComInitializer com;
    if (com.ok()) {
        WmiConnection wmi;
        WmiStatus st = wmi.Connect(L"root\\WMI");
        if (st == WmiStatus::AccessDenied) {
            res.access_denied = true;
            res.detail = "Access Denied connecting to root\\WMI (relaunch as Admin).";
            return res;
        }
        if (st == WmiStatus::Ok) {
            auto sup = wmi.ExecInstanceMethodNoArgs(L"LENOVO_GAMEZONE_DATA", L"IsSupportSmartFan", L"Data");
            if (sup.denied()) {
                res.access_denied = true;
                res.detail = "Access Denied on LENOVO_GAMEZONE_DATA (relaunch as Admin).";
                return res;
            }
            if (sup.ok() && sup.value > 0) {
                WmiStatus set_st = wmi.ExecInstanceMethodUint32InNoOut(
                    L"LENOVO_GAMEZONE_DATA", L"SetSmartFanMode", L"Data", 3);
                if (set_st == WmiStatus::Ok) {
                    res.succeeded = true;
                    res.detail = "LENOVO_GAMEZONE_DATA.SetSmartFanMode(3 = Performance) succeeded.";
                    return res;
                }
                if (set_st == WmiStatus::AccessDenied) {
                    res.access_denied = true;
                    res.detail = "Access Denied on SetSmartFanMode (relaunch as Admin).";
                    return res;
                }
            }
        }
    }

    // Fallback for ThinkBook / IdeaPad models using EnergyDrv instead of GameZone
    HANDLE h = CreateFileW(
        L"\\\\.\\EnergyDrv",
        GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        uint32_t in_val = kEnergyDrvPerfPreset;
        uint32_t out_val = 0;
        DWORD bytes_ret = 0;
        BOOL ok = DeviceIoControl(
            h,
            kIoctlEnergySettings,
            &in_val,
            sizeof(in_val),
            &out_val,
            sizeof(out_val),
            &bytes_ret,
            nullptr);
        CloseHandle(h);
        if (ok) {
            res.succeeded = true;
            res.detail = "EnergyDrv Performance preset (0x0012B001) sent successfully.";
            return res;
        }
    } else if (GetLastError() == ERROR_ACCESS_DENIED) {
        res.access_denied = true;
        res.detail = "Access Denied opening \\\\.\\EnergyDrv (relaunch as Admin).";
        return res;
    }

    if (family == LenovoFamily::ThinkPad) {
        res.detail = "ThinkPad models use Windows Power Mode + LITSSVC (applied in Windows layer above; no separate GameZone toggle).";
    } else {
        res.detail = "No writable Lenovo GameZone or EnergyDrv interface found; relying on Windows Power Mode + LITSSVC.";
    }
    return res;
}

std::optional<int> AtkReadDsts(HANDLE h, uint32_t device_id) {
    uint8_t in_buf[16]{};
    uint8_t out_buf[16]{};
    uint32_t arg_len = 8;
    std::memcpy(in_buf + 0, &kAtkDsts, 4);
    std::memcpy(in_buf + 4, &arg_len, 4);
    std::memcpy(in_buf + 8, &device_id, 4);
    DWORD bytes_ret = 0;
    if (!DeviceIoControl(h, kAtkAcpiIoctl, in_buf, sizeof(in_buf), out_buf, sizeof(out_buf), &bytes_ret, nullptr) ||
        bytes_ret < 4) {
        return std::nullopt;
    }
    uint32_t raw = 0;
    std::memcpy(&raw, out_buf, 4);
    return DecodeAsusDsts(raw);
}

bool AtkWriteDevs(HANDLE h, uint32_t device_id, uint32_t value) {
    uint8_t in_buf[16]{};
    uint8_t out_buf[16]{};
    uint32_t arg_len = 8;
    std::memcpy(in_buf + 0, &kAtkDevs, 4);
    std::memcpy(in_buf + 4, &arg_len, 4);
    std::memcpy(in_buf + 8, &device_id, 4);
    std::memcpy(in_buf + 12, &value, 4);
    DWORD bytes_ret = 0;
    if (!DeviceIoControl(h, kAtkAcpiIoctl, in_buf, sizeof(in_buf), out_buf, sizeof(out_buf), &bytes_ret, nullptr) ||
        bytes_ret < 4) {
        return false;
    }
    int32_t ret = 0;
    std::memcpy(&ret, out_buf, 4);
    return ret == 1;
}

ApplyActionResult ApplyAsusOemLayer() {
    ApplyActionResult res;
    res.layer = "ASUS Firmware Mode";
    res.attempted = true;

    HANDLE h = CreateFileW(
        L"\\\\.\\ATKACPI",
        GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);

    if (h != INVALID_HANDLE_VALUE) {
        if (AtkReadDsts(h, kEpRogPerfMode).has_value()) {
            bool ok = AtkWriteDevs(h, kEpRogPerfMode, 1); // ROG/TUF: 1 = Turbo
            CloseHandle(h);
            res.succeeded = ok;
            res.detail = ok
                             ? "ATKACPI DEVS(0x00120075, 1 = Turbo) succeeded."
                             : "ATKACPI rejected Turbo mode write (check barrel AC adapter).";
            return res;
        }
        if (AtkReadDsts(h, kEpVivoPerfMode).has_value()) {
            // CRITICAL: VivoBook/ZenBook endpoint 0x00110019 uses 2 = Performance (1 is Silent!)
            bool ok = AtkWriteDevs(h, kEpVivoPerfMode, 2);
            CloseHandle(h);
            res.succeeded = ok;
            res.detail = ok
                             ? "ATKACPI DEVS(0x00110019, 2 = Performance) succeeded."
                             : "ATKACPI rejected Performance mode write.";
            return res;
        }
        CloseHandle(h);
        res.detail = "ATKACPI opened, but neither ROG (0x00120075) nor VivoBook (0x00110019) mode endpoint is supported.";
        return res;
    }

    if (GetLastError() == ERROR_ACCESS_DENIED) {
        res.access_denied = true;
    }

    // WMI fallback via AsusAtkWmi_WMNB
    ComInitializer com;
    if (com.ok()) {
        WmiConnection wmi;
        if (wmi.Connect(L"root\\WMI") == WmiStatus::Ok) {
            auto r_rog = wmi.ExecInstanceMethodTwoUint32In(
                L"AsusAtkWmi_WMNB", L"DEVS",
                L"Device_ID", kEpRogPerfMode,
                L"Control_status", 1,
                L"result");
            if (r_rog.denied()) {
                res.access_denied = true;
                res.detail = "Access Denied on AsusAtkWmi_WMNB DEVS (relaunch as Admin).";
                return res;
            }
            if (r_rog.ok() && r_rog.value == 1) {
                res.succeeded = true;
                res.access_denied = false;
                res.detail = "AsusAtkWmi_WMNB DEVS(0x00120075, 1 = Turbo) succeeded.";
                return res;
            }
            auto r_vivo = wmi.ExecInstanceMethodTwoUint32In(
                L"AsusAtkWmi_WMNB", L"DEVS",
                L"Device_ID", kEpVivoPerfMode,
                L"Control_status", 2,
                L"result");
            if (r_vivo.ok() && r_vivo.value == 1) {
                res.succeeded = true;
                res.access_denied = false;
                res.detail = "AsusAtkWmi_WMNB DEVS(0x00110019, 2 = Performance) succeeded.";
                return res;
            }
        }
    }

    res.detail = res.access_denied
                     ? "Access Denied opening \\\\.\\ATKACPI / AsusAtkWmi_WMNB (relaunch as Admin)."
                     : "ASUS ATKACPI / WMI interface not available.";
    return res;
}

} // namespace

std::string ApplyPerformanceReport::FormatSummary() const {
    std::ostringstream os;
    for (const auto& a : actions) {
        os << "[" << (a.succeeded ? "OK" : (a.access_denied ? "ADMIN REQUIRED" : "INFO"))
           << "] " << a.layer << ": " << a.detail << "\n";
    }
    return os.str();
}

ApplyPerformanceReport ApplyMaxPerformanceMode(const SystemIdentity& identity) {
    ApplyPerformanceReport rep;

    auto win_res = ApplyWindowsPowerLayer();
    rep.any_succeeded |= win_res.succeeded;
    rep.any_access_denied |= win_res.access_denied;
    rep.actions.push_back(std::move(win_res));

    if (identity.brand == OemBrand::Lenovo) {
        auto ln_res = ApplyLenovoOemLayer(identity.lenovo_family);
        rep.any_succeeded |= ln_res.succeeded;
        rep.any_access_denied |= ln_res.access_denied;
        rep.actions.push_back(std::move(ln_res));
    } else if (identity.brand == OemBrand::Asus) {
        auto ax_res = ApplyAsusOemLayer();
        rep.any_succeeded |= ax_res.succeeded;
        rep.any_access_denied |= ax_res.access_denied;
        rep.actions.push_back(std::move(ax_res));
    }

    return rep;
}

} // namespace plc::win
