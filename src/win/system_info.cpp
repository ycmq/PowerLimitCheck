#include "probes.h"
#include "wmi_helper.h"
#include "../core/decoders.h"

namespace plc::win {

namespace {

bool CheckProcessElevated() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        return false;
    }
    TOKEN_ELEVATION elevation{};
    DWORD ret_len = 0;
    BOOL ok = GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &ret_len);
    CloseHandle(token);
    return ok && elevation.TokenIsElevated != 0;
}

} // namespace

SystemIdentity CollectSystemIdentity() {
    SystemIdentity id;

    constexpr const wchar_t* kBiosKey = L"HARDWARE\\DESCRIPTION\\System\\BIOS";
    if (auto v = ReadRegString(HKEY_LOCAL_MACHINE, kBiosKey, L"SystemManufacturer")) {
        id.manufacturer = TrimAscii(*v);
    }
    if (auto v = ReadRegString(HKEY_LOCAL_MACHINE, kBiosKey, L"SystemProductName")) {
        id.model = TrimAscii(*v);
    }
    if (auto v = ReadRegString(HKEY_LOCAL_MACHINE, kBiosKey, L"SystemFamily")) {
        id.system_family = TrimAscii(*v);
    }
    if (auto v = ReadRegString(HKEY_LOCAL_MACHINE, kBiosKey, L"BIOSVersion")) {
        id.bios_version = TrimAscii(*v);
    }
    if (auto v = ReadRegString(HKEY_LOCAL_MACHINE,
                               L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
                               L"ProcessorNameString")) {
        id.cpu_name = TrimAscii(*v);
    }

    // Fallback to Win32_ComputerSystem if registry keys were empty.
    if (id.manufacturer.empty() || id.model.empty()) {
        ComInitializer com;
        if (com.ok()) {
            WmiConnection wmi;
            if (wmi.Connect(L"root\\CIMV2") == WmiStatus::Ok) {
                auto objs = wmi.QueryObjects(L"SELECT Manufacturer, Model, SystemFamily FROM Win32_ComputerSystem");
                if (objs.ok() && !objs.value.empty()) {
                    if (id.manufacturer.empty()) {
                        if (auto s = WmiConnection::GetStringProp(objs.value[0], L"Manufacturer")) {
                            id.manufacturer = TrimAscii(*s);
                        }
                    }
                    if (id.model.empty()) {
                        if (auto s = WmiConnection::GetStringProp(objs.value[0], L"Model")) {
                            id.model = TrimAscii(*s);
                        }
                    }
                    if (id.system_family.empty()) {
                        if (auto s = WmiConnection::GetStringProp(objs.value[0], L"SystemFamily")) {
                            id.system_family = TrimAscii(*s);
                        }
                    }
                }
                WmiConnection::ReleaseObjects(objs.value);
            }
        }
    }

    DWORD active = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    if (active > 0) {
        id.logical_cores = static_cast<int>(active);
    } else {
        SYSTEM_INFO si{};
        GetSystemInfo(&si);
        id.logical_cores = static_cast<int>(si.dwNumberOfProcessors);
    }

    id.is_admin = CheckProcessElevated();
    id.brand = DetectOemBrand(id.manufacturer, id.model, id.system_family);
    if (id.brand == OemBrand::Lenovo) {
        id.lenovo_family = DetectLenovoFamily(id.model, id.system_family);
    }
    return id;
}

bool IsServiceRunning(const wchar_t* service_name) {
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) return false;

    SC_HANDLE svc = OpenServiceW(scm, service_name, SERVICE_QUERY_STATUS);
    if (!svc) {
        CloseServiceHandle(scm);
        return false;
    }

    SERVICE_STATUS_PROCESS ssp{};
    DWORD needed = 0;
    BOOL ok = QueryServiceStatusEx(
        svc,
        SC_STATUS_PROCESS_INFO,
        reinterpret_cast<LPBYTE>(&ssp),
        sizeof(ssp),
        &needed);
    CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    return ok && ssp.dwCurrentState == SERVICE_RUNNING;
}

} // namespace plc::win
