#include "probes.h"
#include "win_common.h"

#include <cstdint>
#include <string>
#include <vector>

namespace plc::win {

namespace {

using nvmlDevice_t = void*;
using nvmlReturn_t = int;
constexpr nvmlReturn_t kNvmlSuccess = 0;
constexpr int kNvmlTempGpu = 0;

using NvmlInitFn = nvmlReturn_t(*)();
using NvmlShutdownFn = nvmlReturn_t(*)();
using NvmlDeviceGetCountFn = nvmlReturn_t(*)(unsigned int*);
using NvmlDeviceGetHandleFn = nvmlReturn_t(*)(unsigned int, nvmlDevice_t*);
using NvmlDeviceGetNameFn = nvmlReturn_t(*)(nvmlDevice_t, char*, unsigned int);
using NvmlDeviceGetTempFn = nvmlReturn_t(*)(nvmlDevice_t, int, unsigned int*);
using NvmlDeviceGetPowerUintFn = nvmlReturn_t(*)(nvmlDevice_t, unsigned int*);
using NvmlDeviceGetConstraintsFn = nvmlReturn_t(*)(nvmlDevice_t, unsigned int*, unsigned int*);
using NvmlDeviceGetReasonsFn = nvmlReturn_t(*)(nvmlDevice_t, unsigned long long*);

HMODULE TryLoadNvml() {
    HMODULE mod = LoadSystemDll(L"nvml.dll");
    if (mod) return mod;

    wchar_t prog_files[MAX_PATH]{};
    DWORD n = GetEnvironmentVariableW(L"ProgramFiles", prog_files, MAX_PATH);
    if (n > 0 && n < MAX_PATH - 40) {
        std::wstring path = std::wstring(prog_files) + L"\\NVIDIA Corporation\\NVSMI\\nvml.dll";
        mod = LoadLibraryExW(path.c_str(), nullptr, 0);
    }
    return mod;
}

} // namespace

std::vector<NvmlGpuSnapshot> CollectNvmlGpus() {
    std::vector<NvmlGpuSnapshot> out;
    HMODULE mod = TryLoadNvml();
    if (!mod) return out;

    auto init = GetDllProc<NvmlInitFn>(mod, "nvmlInit_v2");
    if (!init) init = GetDllProc<NvmlInitFn>(mod, "nvmlInit");
    auto shutdown = GetDllProc<NvmlShutdownFn>(mod, "nvmlShutdown");
    auto get_count = GetDllProc<NvmlDeviceGetCountFn>(mod, "nvmlDeviceGetCount_v2");
    if (!get_count) get_count = GetDllProc<NvmlDeviceGetCountFn>(mod, "nvmlDeviceGetCount");
    auto get_handle = GetDllProc<NvmlDeviceGetHandleFn>(mod, "nvmlDeviceGetHandleByIndex_v2");
    if (!get_handle) get_handle = GetDllProc<NvmlDeviceGetHandleFn>(mod, "nvmlDeviceGetHandleByIndex");
    auto get_name = GetDllProc<NvmlDeviceGetNameFn>(mod, "nvmlDeviceGetName");
    auto get_temp = GetDllProc<NvmlDeviceGetTempFn>(mod, "nvmlDeviceGetTemperature");
    auto get_usage = GetDllProc<NvmlDeviceGetPowerUintFn>(mod, "nvmlDeviceGetPowerUsage");
    auto get_def = GetDllProc<NvmlDeviceGetPowerUintFn>(mod, "nvmlDeviceGetPowerManagementDefaultLimit");
    auto get_cur = GetDllProc<NvmlDeviceGetPowerUintFn>(mod, "nvmlDeviceGetPowerManagementLimit");
    auto get_enf = GetDllProc<NvmlDeviceGetPowerUintFn>(mod, "nvmlDeviceGetEnforcedPowerLimit");
    auto get_cst = GetDllProc<NvmlDeviceGetConstraintsFn>(mod, "nvmlDeviceGetPowerManagementLimitConstraints");
    auto get_rsn = GetDllProc<NvmlDeviceGetReasonsFn>(mod, "nvmlDeviceGetCurrentClocksThrottleReasons");
    if (!get_rsn) get_rsn = GetDllProc<NvmlDeviceGetReasonsFn>(mod, "nvmlDeviceGetCurrentClocksEventReasons");

    if (!init || !shutdown || !get_count || !get_handle || init() != kNvmlSuccess) {
        FreeLibrary(mod);
        return out;
    }

    unsigned int count = 0;
    if (get_count(&count) == kNvmlSuccess) {
        if (count > 8) count = 8;
        for (unsigned int i = 0; i < count; ++i) {
            nvmlDevice_t dev = nullptr;
            if (get_handle(i, &dev) != kNvmlSuccess || !dev) continue;

            NvmlGpuSnapshot g;
            g.present = true;
            char name_buf[128]{};
            if (get_name && get_name(dev, name_buf, sizeof(name_buf)) == kNvmlSuccess) {
                g.name = name_buf;
            } else {
                g.name = "NVIDIA GPU " + std::to_string(i);
            }

            unsigned int val = 0;
            if (get_temp && get_temp(dev, kNvmlTempGpu, &val) == kNvmlSuccess) {
                g.temp_c = static_cast<int>(val);
            }
            if (get_usage && get_usage(dev, &val) == kNvmlSuccess) {
                g.power_draw_w = static_cast<double>(val) / 1000.0;
            }
            if (get_def && get_def(dev, &val) == kNvmlSuccess) {
                g.default_limit_w = static_cast<double>(val) / 1000.0;
            }
            if (get_cur && get_cur(dev, &val) == kNvmlSuccess) {
                g.current_limit_w = static_cast<double>(val) / 1000.0;
            }
            if (get_enf && get_enf(dev, &val) == kNvmlSuccess) {
                g.enforced_limit_w = static_cast<double>(val) / 1000.0;
            }
            unsigned int min_mw = 0, max_mw = 0;
            if (get_cst && get_cst(dev, &min_mw, &max_mw) == kNvmlSuccess) {
                g.min_limit_w = static_cast<double>(min_mw) / 1000.0;
                g.max_limit_w = static_cast<double>(max_mw) / 1000.0;
            }
            unsigned long long reasons = 0;
            if (get_rsn && get_rsn(dev, &reasons) == kNvmlSuccess) {
                g.throttle_reasons = static_cast<uint64_t>(reasons);
            }
            out.push_back(std::move(g));
        }
    }

    shutdown();
    FreeLibrary(mod);
    return out;
}

} // namespace plc::win
