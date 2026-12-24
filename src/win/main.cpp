#include "gui_window.h"
#include "power_apply.h"
#include "scanner.h"
#include "../core/report_format.h"

#include <shellapi.h>

#include <cwctype>
#include <string>

namespace {

struct CliOptions {
    bool cli_mode = false;
    bool json = false;
    bool stress = false;
    bool apply_max_perf = false;
    bool help = false;
    std::wstring export_path;
};

CliOptions ParseArgs() {
    CliOptions opts;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return opts;

    for (int i = 1; i < argc; ++i) {
        std::wstring a = argv[i];
        if (a == L"--cli") {
            opts.cli_mode = true;
        } else if (a == L"--json") {
            opts.cli_mode = true;
            opts.json = true;
        } else if (a == L"--stress") {
            opts.cli_mode = true;
            opts.stress = true;
        } else if (a == L"--apply-max-perf") {
            opts.cli_mode = true;
            opts.apply_max_perf = true;
        } else if (a == L"--help" || a == L"-h" || a == L"/?") {
            opts.cli_mode = true;
            opts.help = true;
        } else if (a == L"--export" && i + 1 < argc) {
            opts.cli_mode = true;
            opts.export_path = argv[++i];
        }
    }

    LocalFree(argv);
    return opts;
}

void WriteStdoutUtf8(const std::string& text) {
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD type = (h && h != INVALID_HANDLE_VALUE) ? GetFileType(h) : FILE_TYPE_UNKNOWN;
    bool attached = false;
    HANDLE out = h;

    if (type != FILE_TYPE_PIPE && type != FILE_TYPE_DISK && type != FILE_TYPE_CHAR) {
        if (AttachConsole(ATTACH_PARENT_PROCESS)) {
            attached = true;
            out = CreateFileW(L"CONOUT$", GENERIC_WRITE, FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        }
    }

    if (out && out != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(out, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
        if (attached) {
            CloseHandle(out);
            FreeConsole();
        }
    }
}

bool WriteFileUtf8(const std::wstring& path, const std::string& text) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    BOOL ok = WriteFile(h, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
    CloseHandle(h);
    return ok && written == static_cast<DWORD>(text.size());
}

int VerdictExitCode(plc::VerdictLevel v) {
    switch (v) {
        case plc::VerdictLevel::FullPerformance:
        case plc::VerdictLevel::BalancedOemMode:
            return 0;
        case plc::VerdictLevel::WindowsOrBatteryLimited:
            return 2;
        case plc::VerdictLevel::OemPowerLimited:
            return 3;
        case plc::VerdictLevel::Inconclusive:
            return 1;
    }
    return 1;
}

} // namespace

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE /*hPrevInstance*/, LPSTR /*lpCmdLine*/, int nCmdShow) {
    CliOptions opts = ParseArgs();
    if (!opts.cli_mode) {
        return plc::win::RunGuiApp(hInstance, nCmdShow);
    }

    if (opts.help) {
        WriteStdoutUtf8(
            "PowerLimitCheck - Portable Lenovo & ASUS Manufacturer Power-Limit Detector\n"
            "\n"
            "Usage:\n"
            "  PowerLimitCheck.exe                    Launch GUI\n"
            "  PowerLimitCheck.exe --cli              Run scan and print text report\n"
            "  PowerLimitCheck.exe --json             Run scan and print JSON report\n"
            "  PowerLimitCheck.exe --stress           Include 6-second controlled CPU load probe\n"
            "  PowerLimitCheck.exe --apply-max-perf   Opt-in: apply Best Performance / OEM Performance mode, then re-scan\n"
            "  PowerLimitCheck.exe --export <path>    Write report to file (.json -> JSON format)\n"
            "  PowerLimitCheck.exe --help             Show this help\n"
            "\n"
            "Exit codes:\n"
            "  0  FullPerformance or BalancedOemMode\n"
            "  1  Error or Inconclusive\n"
            "  2  WindowsOrBatteryLimited\n"
            "  3  OemPowerLimited\n");
        return 0;
    }

    std::string apply_banner;
    plc::DiagnosticReport report = plc::win::RunFullScan();
    if (opts.apply_max_perf) {
        plc::win::ApplyPerformanceReport apply_rep = plc::win::ApplyMaxPerformanceMode(report.identity);
        apply_banner = apply_rep.FormatSummary() + "\n============================================================\n\n";
        Sleep(1200);
        report = plc::win::RunFullScan();
    }
    if (opts.stress) {
        report = plc::win::RunLoadProbeAndReanalyze(std::move(report));
    }

    bool export_json = opts.json;
    if (!opts.export_path.empty() && opts.export_path.size() >= 5) {
        std::wstring tail = opts.export_path.substr(opts.export_path.size() - 5);
        for (auto& ch : tail) ch = towlower(ch);
        if (tail == L".json") export_json = true;
    }

    std::string out = opts.json ? plc::FormatJsonReport(report) : (apply_banner + plc::FormatTextReport(report));
    WriteStdoutUtf8(out);

    if (!opts.export_path.empty()) {
        std::string file_out = export_json ? plc::FormatJsonReport(report) : (apply_banner + plc::FormatTextReport(report));
        if (!WriteFileUtf8(opts.export_path, file_out)) {
            return 1;
        }
    }

    return VerdictExitCode(report.verdict);
}
