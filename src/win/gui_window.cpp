#include "gui_window.h"
#include "power_apply.h"
#include "scanner.h"
#include "../core/report_format.h"

#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cwctype>
#include <string>
#include <thread>
#include <vector>

namespace plc::win {

namespace {

constexpr int IDI_APP_ICON = 101;

constexpr UINT WM_PLC_SCAN_DONE      = WM_APP + 1;
constexpr UINT WM_PLC_LOAD_PROGRESS  = WM_APP + 2;
constexpr UINT WM_PLC_LOAD_DONE      = WM_APP + 3;
constexpr UINT WM_PLC_STATUS         = WM_APP + 4;
constexpr UINT WM_PLC_APPLY_DONE     = WM_APP + 5;

constexpr int IDC_LIST_FINDINGS = 2001;
constexpr int IDC_EDIT_DETAILS  = 2002;
constexpr int IDC_BTN_RESCAN    = 2010;
constexpr int IDC_BTN_LOAD      = 2011;
constexpr int IDC_BTN_EXPORT    = 2012;
constexpr int IDC_BTN_COPY      = 2013;
constexpr int IDC_BTN_ADMIN     = 2014;
constexpr int IDC_BTN_APPLY     = 2015;

// Dark-slate palette
constexpr COLORREF kBgWindow      = RGB(15, 23, 42);    // #0F172A
constexpr COLORREF kBgSurface     = RGB(30, 41, 59);    // #1E293B
constexpr COLORREF kBgSurfaceAlt  = RGB(23, 33, 50);    // #172132
constexpr COLORREF kBorderSubtle  = RGB(51, 65, 85);    // #334155
constexpr COLORREF kTextPrimary   = RGB(241, 245, 249); // #F1F5F9
constexpr COLORREF kTextSecondary = RGB(148, 163, 184); // #94A3B8
constexpr COLORREF kTextMuted     = RGB(100, 116, 139); // #64748B

constexpr COLORREF kAccentEmerald = RGB(16, 185, 129);
constexpr COLORREF kAccentCyan    = RGB(6, 182, 212);
constexpr COLORREF kAccentAmber   = RGB(245, 158, 11);
constexpr COLORREF kAccentRose    = RGB(244, 63, 94);
constexpr COLORREF kAccentSlate   = RGB(100, 116, 139);
constexpr COLORREF kAccentBlue    = RGB(59, 130, 246);

using SetProcessDpiAwarenessContextFn = BOOL(WINAPI*)(HANDLE);
using GetDpiForWindowFn = UINT(WINAPI*)(HWND);
using DwmSetWindowAttributeFn = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
using SetWindowThemeFn = HRESULT(WINAPI*)(HWND, LPCWSTR, LPCWSTR);

void EnablePerMonitorDpi() {
    HMODULE user32 = LoadSystemDll(L"user32.dll");
    if (!user32) return;
    auto fn = GetDllProc<SetProcessDpiAwarenessContextFn>(user32, "SetProcessDpiAwarenessContext");
    if (fn) {
        // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 = (DPI_AWARENESS_CONTEXT)-4
        fn(reinterpret_cast<HANDLE>(static_cast<intptr_t>(-4)));
    }
    FreeLibrary(user32);
}

UINT QueryWindowDpi(HWND hwnd) {
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32) {
        auto fn = GetDllProc<GetDpiForWindowFn>(user32, "GetDpiForWindow");
        if (fn) {
            UINT d = fn(hwnd);
            if (d >= 72) return d;
        }
    }
    return 96;
}

void EnableDarkTitleBar(HWND hwnd) {
    HMODULE dwm = LoadSystemDll(L"dwmapi.dll");
    if (!dwm) return;
    auto fn = GetDllProc<DwmSetWindowAttributeFn>(dwm, "DwmSetWindowAttribute");
    if (fn) {
        BOOL dark = TRUE;
        if (FAILED(fn(hwnd, 20, &dark, sizeof(dark)))) {
            fn(hwnd, 19, &dark, sizeof(dark));
        }
    }
    FreeLibrary(dwm);
}

void TryApplyDarkTheme(HWND ctrl) {
    HMODULE ux = LoadSystemDll(L"uxtheme.dll");
    if (!ux) return;
    auto fn = GetDllProc<SetWindowThemeFn>(ux, "SetWindowTheme");
    if (fn) {
        fn(ctrl, L"DarkMode_Explorer", nullptr);
    }
    FreeLibrary(ux);
}

COLORREF VerdictColor(VerdictLevel v) {
    switch (v) {
        case VerdictLevel::FullPerformance:         return kAccentEmerald;
        case VerdictLevel::BalancedOemMode:         return kAccentCyan;
        case VerdictLevel::WindowsOrBatteryLimited: return kAccentAmber;
        case VerdictLevel::OemPowerLimited:         return kAccentRose;
        case VerdictLevel::Inconclusive:            return kAccentSlate;
    }
    return kAccentSlate;
}

COLORREF SeverityColor(Severity s) {
    switch (s) {
        case Severity::Critical: return kAccentRose;
        case Severity::Warning:  return kAccentAmber;
        case Severity::Info:     return kAccentCyan;
        case Severity::Ok:       return kAccentEmerald;
    }
    return kAccentSlate;
}

struct AppState {
    HWND hwnd = nullptr;
    HWND list_findings = nullptr;
    HWND edit_details = nullptr;
    HWND btn_rescan = nullptr;
    HWND btn_load = nullptr;
    HWND btn_apply = nullptr;
    HWND btn_export = nullptr;
    HWND btn_copy = nullptr;
    HWND btn_admin = nullptr;

    HFONT font_title = nullptr;
    HFONT font_sub = nullptr;
    HFONT font_card_val = nullptr;
    HFONT font_ui = nullptr;
    HFONT font_small = nullptr;
    HFONT font_bold = nullptr;
    HBRUSH brush_surface = nullptr;

    UINT dpi = 96;
    bool busy = false;
    int progress_pct = -1;
    std::wstring status_text = L"Initializing diagnostic scan...";

    bool has_report = false;
    DiagnosticReport report;
    std::vector<std::wstring> status_col_cache;

    std::atomic<bool> cancel_worker{false};
    std::thread worker;

    int S(int px) const { return MulDiv(px, static_cast<int>(dpi), 96); }

    void RecreateFonts() {
        auto del = [](HFONT& f) {
            if (f) { DeleteObject(f); f = nullptr; }
        };
        del(font_title);
        del(font_sub);
        del(font_card_val);
        del(font_ui);
        del(font_small);
        del(font_bold);

        auto mk = [&](int pt, int weight) -> HFONT {
            return CreateFontW(
                -MulDiv(pt, static_cast<int>(dpi), 72),
                0, 0, 0, weight, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        };
        font_title    = mk(14, FW_SEMIBOLD);
        font_sub      = mk(9, FW_NORMAL);
        font_card_val = mk(10, FW_SEMIBOLD);
        font_ui       = mk(9, FW_NORMAL);
        font_small    = mk(8, FW_SEMIBOLD);
        font_bold     = mk(9, FW_SEMIBOLD);
    }

    void JoinWorker() {
        if (worker.joinable()) {
            worker.join();
        }
    }
};

void FillRoundRect(HDC hdc, const RECT& r, int radius, COLORREF fill, COLORREF border, int border_w = 1) {
    HBRUSH br = CreateSolidBrush(fill);
    HPEN pen = CreatePen(PS_SOLID, border_w, border);
    HGDIOBJ old_br = SelectObject(hdc, br);
    HGDIOBJ old_pen = SelectObject(hdc, pen);
    RoundRect(hdc, r.left, r.top, r.right, r.bottom, radius, radius);
    SelectObject(hdc, old_br);
    SelectObject(hdc, old_pen);
    DeleteObject(br);
    DeleteObject(pen);
}

void DrawTextClipped(HDC hdc, const std::wstring& text, RECT r, COLORREF color, HFONT font, UINT flags = DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS) {
    SetTextColor(hdc, color);
    SetBkMode(hdc, TRANSPARENT);
    HGDIOBJ old = SelectObject(hdc, font);
    DrawTextW(hdc, text.c_str(), static_cast<int>(text.size()), &r, flags | DT_NOPREFIX);
    SelectObject(hdc, old);
}

void SetButtonsEnabled(AppState* st, bool enabled) {
    EnableWindow(st->btn_rescan, enabled);
    EnableWindow(st->btn_load, enabled);
    EnableWindow(st->btn_apply, enabled && st->has_report);
    EnableWindow(st->btn_export, enabled && st->has_report);
    EnableWindow(st->btn_copy, enabled && st->has_report);
    bool show_admin = st->has_report ? !st->report.identity.is_admin : true;
    EnableWindow(st->btn_admin, enabled && show_admin);
    InvalidateRect(st->btn_rescan, nullptr, FALSE);
    InvalidateRect(st->btn_load, nullptr, FALSE);
    InvalidateRect(st->btn_apply, nullptr, FALSE);
    InvalidateRect(st->btn_export, nullptr, FALSE);
    InvalidateRect(st->btn_copy, nullptr, FALSE);
    InvalidateRect(st->btn_admin, nullptr, FALSE);
}

void UpdateDetailsPanel(AppState* st, int selected_index) {
    if (!st->has_report) {
        SetWindowTextW(st->edit_details, L"Scan in progress...");
        return;
    }

    std::wstring text;
    if (selected_index >= 0 && static_cast<size_t>(selected_index) < st->report.findings.size()) {
        const auto& f = st->report.findings[static_cast<size_t>(selected_index)];
        text = L"[" + Utf8ToWide(SeverityToString(f.severity)) + L"]  " +
               Utf8ToWide(f.category) + L"  —  " + Utf8ToWide(f.title) + L"\r\n" +
               L"Observed: " + Utf8ToWide(f.observed) + L"    |    Expected: " + Utf8ToWide(f.expected) + L"\r\n\r\n" +
               L"Why this matters: " + Utf8ToWide(f.explanation) + L"\r\n\r\n" +
               L"Recommended action: " + Utf8ToWide(f.remediation);
    } else {
        text = Utf8ToWide(st->report.verdict_headline) + L"\r\n" +
               Utf8ToWide(st->report.verdict_summary) + L"\r\n\r\n" +
               L"Recommended action: " + Utf8ToWide(st->report.top_remediation) + L"\r\n" +
               L"(Select any row above to inspect its technical details and remediation steps.)";
    }
    SetWindowTextW(st->edit_details, text.c_str());
}

void PopulateFindingsList(AppState* st) {
    SendMessageW(st->list_findings, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(st->list_findings);
    st->status_col_cache.clear();

    if (st->has_report) {
        for (size_t i = 0; i < st->report.findings.size(); ++i) {
            const auto& f = st->report.findings[i];
            std::wstring sev = Utf8ToWide(SeverityToString(f.severity));
            std::wstring cat = Utf8ToWide(f.category);
            std::wstring title = Utf8ToWide(f.title);
            std::wstring obs = Utf8ToWide(f.observed);
            std::wstring exp = Utf8ToWide(f.expected);
            std::wstring rem = Utf8ToWide(f.remediation);
            st->status_col_cache.push_back(sev);

            LVITEMW item{};
            item.mask = LVIF_TEXT;
            item.iItem = static_cast<int>(i);
            item.iSubItem = 0;
            item.pszText = sev.data();
            ListView_InsertItem(st->list_findings, &item);

            ListView_SetItemText(st->list_findings, static_cast<int>(i), 1, cat.data());
            ListView_SetItemText(st->list_findings, static_cast<int>(i), 2, title.data());
            ListView_SetItemText(st->list_findings, static_cast<int>(i), 3, obs.data());
            ListView_SetItemText(st->list_findings, static_cast<int>(i), 4, exp.data());
            ListView_SetItemText(st->list_findings, static_cast<int>(i), 5, rem.data());
        }
    }

    SendMessageW(st->list_findings, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(st->list_findings, nullptr, TRUE);

    if (st->has_report && !st->report.findings.empty()) {
        ListView_SetItemState(st->list_findings, 0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        UpdateDetailsPanel(st, 0);
    } else {
        UpdateDetailsPanel(st, -1);
    }
}

void StartScan(AppState* st) {
    if (st->busy) return;
    st->JoinWorker();
    st->busy = true;
    st->progress_pct = -1;
    st->status_text = L"Running diagnostic scan...";
    st->cancel_worker.store(false);
    SetButtonsEnabled(st, false);
    InvalidateRect(st->hwnd, nullptr, FALSE);

    HWND hwnd = st->hwnd;
    st->worker = std::thread([hwnd]() {
        auto* report_ptr = new DiagnosticReport(RunFullScan([hwnd](const char* msg) {
            auto* s = new std::string(msg ? msg : "");
            PostMessageW(hwnd, WM_PLC_STATUS, 0, reinterpret_cast<LPARAM>(s));
        }));
        PostMessageW(hwnd, WM_PLC_SCAN_DONE, 0, reinterpret_cast<LPARAM>(report_ptr));
    });
}

void StartLoadProbe(AppState* st) {
    if (st->busy) return;
    st->JoinWorker();
    st->busy = true;
    st->progress_pct = 0;
    st->status_text = L"Starting 6-second controlled CPU load probe...";
    st->cancel_worker.store(false);
    SetButtonsEnabled(st, false);
    InvalidateRect(st->hwnd, nullptr, FALSE);

    HWND hwnd = st->hwnd;
    DiagnosticReport seed = st->report;
    auto* cancel_ptr = &st->cancel_worker;
    st->worker = std::thread([hwnd, seed, cancel_ptr]() {
        auto* report_ptr = new DiagnosticReport(RunLoadProbeAndReanalyze(
            std::move(seed),
            cancel_ptr,
            [hwnd](int pct, const char* msg) {
                auto* s = new std::string(msg ? msg : "");
                PostMessageW(hwnd, WM_PLC_LOAD_PROGRESS, static_cast<WPARAM>(pct), reinterpret_cast<LPARAM>(s));
            }));
        PostMessageW(hwnd, WM_PLC_LOAD_DONE, 0, reinterpret_cast<LPARAM>(report_ptr));
    });
}

struct ApplyDonePayload {
    ApplyPerformanceReport apply_report;
    DiagnosticReport scan_report;
};

void StartApplyMaxPerf(AppState* st) {
    if (st->busy || !st->has_report) return;

    int choice = MessageBoxW(
        st->hwnd,
        L"Apply Max Performance mode now?\n\n"
        L"This will:\n"
        L"  • Set Windows base power plan to Balanced + Best Performance overlay\n"
        L"  • Set AC Max CPU State = 100%, Boost = Aggressive, Cooling = Active\n"
        L"  • Switch Lenovo (GameZone / EnergyDrv) or ASUS (ATKACPI) mode to Performance/Turbo if supported\n"
        L"  • Wait 1.2s and automatically re-scan to verify if limits cleared\n\n"
        L"(No BIOS settings or permanent driver files are modified.)",
        L"Confirm Apply Max Performance",
        MB_ICONQUESTION | MB_YESNO);
    if (choice != IDYES) return;

    st->JoinWorker();
    st->busy = true;
    st->progress_pct = -1;
    st->status_text = L"Applying Max Performance mode and re-scanning...";
    st->cancel_worker.store(false);
    SetButtonsEnabled(st, false);
    InvalidateRect(st->hwnd, nullptr, FALSE);

    HWND hwnd = st->hwnd;
    SystemIdentity identity = st->report.identity;
    st->worker = std::thread([hwnd, identity]() {
        auto* payload = new ApplyDonePayload();
        payload->apply_report = ApplyMaxPerformanceMode(identity);
        auto* s = new std::string("Waiting for firmware/OS power policy to settle, then re-scanning...");
        PostMessageW(hwnd, WM_PLC_STATUS, 0, reinterpret_cast<LPARAM>(s));
        Sleep(1200);
        payload->scan_report = RunFullScan([hwnd](const char* msg) {
            auto* m = new std::string(msg ? msg : "");
            PostMessageW(hwnd, WM_PLC_STATUS, 0, reinterpret_cast<LPARAM>(m));
        });
        PostMessageW(hwnd, WM_PLC_APPLY_DONE, 0, reinterpret_cast<LPARAM>(payload));
    });
}

void CopySummaryToClipboard(AppState* st) {
    if (!st->has_report) return;
    std::wstring text = Utf8ToWide(FormatTextReport(st->report));
    if (!OpenClipboard(st->hwnd)) return;
    EmptyClipboard();
    size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (mem) {
        void* p = GlobalLock(mem);
        if (p) {
            std::memcpy(p, text.c_str(), bytes);
            GlobalUnlock(mem);
            SetClipboardData(CF_UNICODETEXT, mem);
        } else {
            GlobalFree(mem);
        }
    }
    CloseClipboard();
    st->status_text = L"Full diagnostic report copied to clipboard.";
    InvalidateRect(st->hwnd, nullptr, FALSE);
}

void ExportReportDialog(AppState* st) {
    if (!st->has_report) return;
    wchar_t file_buf[MAX_PATH] = L"PowerLimitCheck-Report.txt";
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = st->hwnd;
    ofn.lpstrFilter = L"Text Report (*.txt)\0*.txt\0JSON Report (*.json)\0*.json\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = file_buf;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrDefExt = L"txt";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;

    if (!GetSaveFileNameW(&ofn)) return;

    std::wstring path = file_buf;
    bool as_json = (ofn.nFilterIndex == 2);
    if (path.size() >= 5) {
        std::wstring tail = path.substr(path.size() - 5);
        for (auto& ch : tail) ch = towlower(ch);
        if (tail == L".json") as_json = true;
    }

    std::string content = as_json ? FormatJsonReport(st->report) : FormatTextReport(st->report);
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        MessageBoxW(st->hwnd, L"Could not open the selected file for writing.", L"Export Failed", MB_ICONERROR | MB_OK);
        return;
    }
    DWORD written = 0;
    WriteFile(h, content.data(), static_cast<DWORD>(content.size()), &written, nullptr);
    CloseHandle(h);
    st->status_text = L"Exported report to " + path;
    InvalidateRect(st->hwnd, nullptr, FALSE);
}

void RelaunchAsAdmin(AppState* st) {
    wchar_t exe_path[MAX_PATH]{};
    DWORD n = GetModuleFileNameW(nullptr, exe_path, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return;
    HINSTANCE res = ShellExecuteW(st->hwnd, L"runas", exe_path, nullptr, nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<intptr_t>(res) > 32) {
        PostMessageW(st->hwnd, WM_CLOSE, 0, 0);
    }
}

void LayoutControls(AppState* st, int cw, int ch) {
    const int pad = st->S(18);
    const int header_h = st->S(54);
    const int banner_h = st->S(92);
    const int cards_h = st->S(64);
    const int btn_bar_h = st->S(36);
    const int details_h = st->S(110);
    const int status_h = st->S(26);
    const int gap = st->S(10);

    int y = pad + header_h + gap + banner_h + gap + cards_h + gap;

    // Toolbar buttons
    int bx = pad;
    int bw_rescan = st->S(82);
    int bw_load   = st->S(118);
    int bw_apply  = st->S(122);
    int bw_export = st->S(84);
    int bw_copy   = st->S(68);
    int bw_admin  = st->S(138);
    int btn_h     = st->S(32);

    MoveWindow(st->btn_rescan, bx, y, bw_rescan, btn_h, TRUE); bx += bw_rescan + st->S(8);
    MoveWindow(st->btn_load,   bx, y, bw_load,   btn_h, TRUE); bx += bw_load   + st->S(8);
    MoveWindow(st->btn_apply,  bx, y, bw_apply,  btn_h, TRUE); bx += bw_apply  + st->S(8);
    MoveWindow(st->btn_export, bx, y, bw_export, btn_h, TRUE); bx += bw_export + st->S(8);
    MoveWindow(st->btn_copy,   bx, y, bw_copy,   btn_h, TRUE);
    MoveWindow(st->btn_admin,  cw - pad - bw_admin, y, bw_admin, btn_h, TRUE);

    y += btn_bar_h + st->S(6);

    int list_h = std::max(st->S(120), ch - y - details_h - status_h - gap * 2 - st->S(6));
    MoveWindow(st->list_findings, pad, y, cw - pad * 2, list_h, TRUE);

    // Resize columns nicely
    int total_w = cw - pad * 2 - st->S(24);
    if (total_w > 300) {
        int c0 = st->S(82);
        int c1 = st->S(106);
        int c3 = st->S(150);
        int c4 = st->S(145);
        int rem = std::max(st->S(200), total_w - c0 - c1 - c3 - c4);
        int c2 = rem * 52 / 100;
        int c5 = rem - c2;
        ListView_SetColumnWidth(st->list_findings, 0, c0);
        ListView_SetColumnWidth(st->list_findings, 1, c1);
        ListView_SetColumnWidth(st->list_findings, 2, c2);
        ListView_SetColumnWidth(st->list_findings, 3, c3);
        ListView_SetColumnWidth(st->list_findings, 4, c4);
        ListView_SetColumnWidth(st->list_findings, 5, c5);
    }

    int dy = y + list_h + gap;
    MoveWindow(st->edit_details, pad, dy, cw - pad * 2, details_h, TRUE);
}

void PaintDashboard(AppState* st, HDC hdc, int cw, int ch) {
    // Background fill
    RECT full{0, 0, cw, ch};
    HBRUSH bg_br = CreateSolidBrush(kBgWindow);
    FillRect(hdc, &full, bg_br);
    DeleteObject(bg_br);

    const int pad = st->S(18);
    const int gap = st->S(10);

    // 1. Header bar
    int y = pad;
    int header_h = st->S(54);
    RECT hdr_rect{pad, y, cw - pad, y + header_h};
    FillRoundRect(hdc, hdr_rect, st->S(10), kBgSurface, kBorderSubtle);

    std::wstring title = L"PowerLimitCheck";
    std::wstring subtitle = L"Detecting Lenovo & ASUS manufacturer power limits...";
    std::wstring pill_text = L"Checking...";
    COLORREF pill_col = kAccentSlate;

    if (st->has_report) {
        const auto& id = st->report.identity;
        title = Utf8ToWide(id.manufacturer.empty() ? "Unknown OEM" : id.manufacturer) + L"  " +
                Utf8ToWide(id.model.empty() ? "" : id.model);
        subtitle = Utf8ToWide(id.cpu_name) + L"   •   BIOS " + Utf8ToWide(id.bios_version) +
                   L"   •   " + std::to_wstring(id.logical_cores) + L" threads";
        pill_text = id.is_admin ? L"ADMIN" : L"STANDARD USER";
        pill_col = id.is_admin ? kAccentEmerald : kAccentAmber;
    }

    RECT t_rc{hdr_rect.left + st->S(16), hdr_rect.top + st->S(6), hdr_rect.right - st->S(150), hdr_rect.top + st->S(30)};
    DrawTextClipped(hdc, title, t_rc, kTextPrimary, st->font_title);

    RECT s_rc{hdr_rect.left + st->S(16), hdr_rect.top + st->S(30), hdr_rect.right - st->S(150), hdr_rect.bottom - st->S(6)};
    DrawTextClipped(hdc, subtitle, s_rc, kTextSecondary, st->font_sub);

    RECT pill_rc{hdr_rect.right - st->S(136), hdr_rect.top + st->S(14), hdr_rect.right - st->S(14), hdr_rect.bottom - st->S(14)};
    FillRoundRect(hdc, pill_rc, st->S(12), kBgSurfaceAlt, pill_col, 1);
    DrawTextClipped(hdc, pill_text, pill_rc, pill_col, st->font_small, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    // 2. Hero Verdict Banner
    y += header_h + gap;
    int banner_h = st->S(92);
    COLORREF v_col = st->has_report ? VerdictColor(st->report.verdict) : kAccentCyan;
    RECT ban_rc{pad, y, cw - pad, y + banner_h};
    FillRoundRect(hdc, ban_rc, st->S(10), kBgSurface, v_col, 2);

    // Left accent stripe
    RECT stripe{ban_rc.left + st->S(2), ban_rc.top + st->S(8), ban_rc.left + st->S(8), ban_rc.bottom - st->S(8)};
    HBRUSH st_br = CreateSolidBrush(v_col);
    FillRect(hdc, &stripe, st_br);
    DeleteObject(st_br);

    std::wstring v_head = st->has_report
                              ? Utf8ToWide(st->report.verdict_headline)
                              : (st->busy ? st->status_text : L"Ready to scan");
    std::wstring v_sum = st->has_report
                             ? Utf8ToWide(st->report.verdict_summary)
                             : L"Reading Windows power policy, PDH counters, Event Log, NVML, and OEM firmware...";
    std::wstring v_rem = st->has_report
                             ? (L"Action: " + Utf8ToWide(st->report.top_remediation))
                             : L"Strictly read-only probes — no BIOS or EC writes are performed.";

    RECT vh_rc{ban_rc.left + st->S(22), ban_rc.top + st->S(10), ban_rc.right - st->S(18), ban_rc.top + st->S(36)};
    DrawTextClipped(hdc, v_head, vh_rc, v_col, st->font_title);

    RECT vs_rc{ban_rc.left + st->S(22), ban_rc.top + st->S(38), ban_rc.right - st->S(18), ban_rc.top + st->S(60)};
    DrawTextClipped(hdc, v_sum, vs_rc, kTextPrimary, st->font_ui);

    RECT vr_rc{ban_rc.left + st->S(22), ban_rc.top + st->S(62), ban_rc.right - st->S(18), ban_rc.bottom - st->S(8)};
    DrawTextClipped(hdc, v_rem, vr_rc, kTextSecondary, st->font_sub);

    // 3. Four Telemetry Summary Cards
    y += banner_h + gap;
    int cards_h = st->S(64);
    int card_gap = st->S(10);
    int card_w = (cw - pad * 2 - card_gap * 3) / 4;

    const wchar_t* card_titles[4] = {L"OEM PROFILE", L"POWER & ADAPTER", L"CPU LIMITS", L"GPU POWER"};
    std::wstring card_vals[4] = {L"—", L"—", L"—", L"—"};
    if (st->has_report) {
        card_vals[0] = Utf8ToWide(st->report.oem_profile_label);
        card_vals[1] = Utf8ToWide(st->report.power_source_label);
        card_vals[2] = Utf8ToWide(st->report.cpu_limit_label);
        card_vals[3] = Utf8ToWide(st->report.gpu_limit_label);
    }

    for (int i = 0; i < 4; ++i) {
        int cx = pad + i * (card_w + card_gap);
        int right = (i == 3) ? (cw - pad) : (cx + card_w);
        RECT crc{cx, y, right, y + cards_h};
        FillRoundRect(hdc, crc, st->S(8), kBgSurface, kBorderSubtle);

        RECT lbl{crc.left + st->S(12), crc.top + st->S(10), crc.right - st->S(10), crc.top + st->S(26)};
        DrawTextClipped(hdc, card_titles[i], lbl, kTextMuted, st->font_small);

        RECT val{crc.left + st->S(12), crc.top + st->S(28), crc.right - st->S(10), crc.bottom - st->S(10)};
        DrawTextClipped(hdc, card_vals[i], val, kTextPrimary, st->font_card_val);
    }

    // 4. Bottom status strip & optional progress bar
    int status_h = st->S(26);
    RECT st_rc{pad, ch - status_h, cw - pad - (st->progress_pct >= 0 ? st->S(170) : 0), ch - st->S(4)};
    DrawTextClipped(hdc, st->status_text, st_rc, kTextSecondary, st->font_sub);

    if (st->progress_pct >= 0) {
        RECT pbg{cw - pad - st->S(160), ch - status_h + st->S(6), cw - pad, ch - st->S(10)};
        FillRoundRect(hdc, pbg, st->S(4), kBgSurface, kBorderSubtle);
        int fill_w = (pbg.right - pbg.left - 2) * std::clamp(st->progress_pct, 0, 100) / 100;
        if (fill_w > 0) {
            RECT pfg{pbg.left + 1, pbg.top + 1, pbg.left + 1 + fill_w, pbg.bottom - 1};
            HBRUSH pbr = CreateSolidBrush(kAccentCyan);
            FillRect(hdc, &pfg, pbr);
            DeleteObject(pbr);
        }
    }
}

void DrawOwnerButton(AppState* st, const DRAWITEMSTRUCT* dis) {
    int id = static_cast<int>(dis->CtlID);
    bool disabled = (dis->itemState & ODS_DISABLED) != 0;
    bool pressed = (dis->itemState & ODS_SELECTED) != 0;

    bool accent_admin = (id == IDC_BTN_ADMIN && st->has_report && st->report.needs_admin_hint && !st->report.identity.is_admin);
    bool accent_load = (id == IDC_BTN_LOAD && !disabled);
    bool accent_apply = (id == IDC_BTN_APPLY && !disabled);

    COLORREF fill = kBgSurface;
    COLORREF border = kBorderSubtle;
    COLORREF fg = kTextPrimary;

    if (disabled) {
        fill = kBgSurfaceAlt;
        border = RGB(38, 49, 66);
        fg = kTextMuted;
    } else if (accent_admin) {
        fill = pressed ? RGB(180, 83, 9) : RGB(120, 53, 15);
        border = kAccentAmber;
        fg = RGB(254, 243, 199);
    } else if (accent_apply) {
        fill = pressed ? RGB(4, 120, 87) : RGB(6, 78, 59);
        border = kAccentEmerald;
        fg = RGB(209, 250, 229);
    } else if (accent_load) {
        fill = pressed ? RGB(30, 64, 175) : RGB(23, 37, 84);
        border = kAccentBlue;
        fg = RGB(219, 234, 254);
    } else if (pressed) {
        fill = RGB(51, 65, 85);
        border = kAccentCyan;
    }

    FillRoundRect(dis->hDC, dis->rcItem, st->S(6), fill, border, 1);

    wchar_t buf[64]{};
    GetWindowTextW(dis->hwndItem, buf, 64);
    DrawTextClipped(dis->hDC, buf, dis->rcItem, fg, st->font_bold, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* st = reinterpret_cast<AppState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    switch (msg) {
        case WM_CREATE: {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            st = reinterpret_cast<AppState*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
            st->hwnd = hwnd;
            st->dpi = QueryWindowDpi(hwnd);
            st->RecreateFonts();
            st->brush_surface = CreateSolidBrush(kBgSurface);

            EnableDarkTitleBar(hwnd);

            HINSTANCE hi = cs->hInstance;
            st->btn_rescan = CreateWindowW(L"BUTTON", L"Re-Scan", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(IDC_BTN_RESCAN), hi, nullptr);
            st->btn_load   = CreateWindowW(L"BUTTON", L"6s Load Probe", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(IDC_BTN_LOAD), hi, nullptr);
            st->btn_apply  = CreateWindowW(L"BUTTON", L"Apply Max Perf", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(IDC_BTN_APPLY), hi, nullptr);
            st->btn_export = CreateWindowW(L"BUTTON", L"Export...", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(IDC_BTN_EXPORT), hi, nullptr);
            st->btn_copy   = CreateWindowW(L"BUTTON", L"Copy", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(IDC_BTN_COPY), hi, nullptr);
            st->btn_admin  = CreateWindowW(L"BUTTON", L"Relaunch as Admin", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(IDC_BTN_ADMIN), hi, nullptr);

            st->list_findings = CreateWindowExW(
                WS_EX_CLIENTEDGE,
                WC_LISTVIEWW,
                L"",
                WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
                0, 0, 0, 0,
                hwnd,
                reinterpret_cast<HMENU>(IDC_LIST_FINDINGS),
                hi,
                nullptr);
            ListView_SetExtendedListViewStyle(st->list_findings, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_GRIDLINES);
            ListView_SetBkColor(st->list_findings, kBgSurface);
            ListView_SetTextBkColor(st->list_findings, kBgSurface);
            ListView_SetTextColor(st->list_findings, kTextPrimary);
            SendMessageW(st->list_findings, WM_SETFONT, reinterpret_cast<WPARAM>(st->font_ui), TRUE);
            TryApplyDarkTheme(st->list_findings);

            const wchar_t* cols[] = {L"Status", L"Category", L"Check", L"Observed", L"Expected / Max", L"Summary / Fix"};
            for (int i = 0; i < 6; ++i) {
                LVCOLUMNW col{};
                col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
                col.iSubItem = i;
                col.cx = st->S(120);
                col.pszText = const_cast<wchar_t*>(cols[i]);
                ListView_InsertColumn(st->list_findings, i, &col);
            }

            st->edit_details = CreateWindowExW(
                WS_EX_CLIENTEDGE,
                L"EDIT",
                L"Initializing diagnostic scan...",
                WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
                0, 0, 0, 0,
                hwnd,
                reinterpret_cast<HMENU>(IDC_EDIT_DETAILS),
                hi,
                nullptr);
            SendMessageW(st->edit_details, WM_SETFONT, reinterpret_cast<WPARAM>(st->font_ui), TRUE);
            TryApplyDarkTheme(st->edit_details);

            RECT rc{};
            GetClientRect(hwnd, &rc);
            LayoutControls(st, rc.right - rc.left, rc.bottom - rc.top);

            StartScan(st);
            return 0;
        }

        case WM_GETMINMAXINFO: {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
            UINT dpi = st ? st->dpi : 96;
            mmi->ptMinTrackSize.x = MulDiv(780, static_cast<int>(dpi), 96);
            mmi->ptMinTrackSize.y = MulDiv(560, static_cast<int>(dpi), 96);
            return 0;
        }

        case WM_DPICHANGED: {
            if (!st) break;
            st->dpi = HIWORD(wp);
            st->RecreateFonts();
            SendMessageW(st->list_findings, WM_SETFONT, reinterpret_cast<WPARAM>(st->font_ui), TRUE);
            SendMessageW(st->edit_details, WM_SETFONT, reinterpret_cast<WPARAM>(st->font_ui), TRUE);
            auto* suggested = reinterpret_cast<RECT*>(lp);
            SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                         suggested->right - suggested->left, suggested->bottom - suggested->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }

        case WM_SIZE: {
            if (st) {
                LayoutControls(st, LOWORD(lp), HIWORD(lp));
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }

        case WM_ERASEBKGND:
            return 1; // Double-buffered WM_PAINT handles background cleanly.

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            if (st) {
                RECT rc{};
                GetClientRect(hwnd, &rc);
                int cw = rc.right - rc.left;
                int ch = rc.bottom - rc.top;
                if (cw > 0 && ch > 0) {
                    HDC mem_dc = CreateCompatibleDC(hdc);
                    HBITMAP mem_bmp = CreateCompatibleBitmap(hdc, cw, ch);
                    HGDIOBJ old_bmp = SelectObject(mem_dc, mem_bmp);
                    PaintDashboard(st, mem_dc, cw, ch);
                    BitBlt(hdc, 0, 0, cw, ch, mem_dc, 0, 0, SRCCOPY);
                    SelectObject(mem_dc, old_bmp);
                    DeleteObject(mem_bmp);
                    DeleteDC(mem_dc);
                }
            }
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_DRAWITEM: {
            if (st) {
                DrawOwnerButton(st, reinterpret_cast<DRAWITEMSTRUCT*>(lp));
                return TRUE;
            }
            break;
        }

        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLOREDIT: {
            if (st) {
                HDC hdc = reinterpret_cast<HDC>(wp);
                SetTextColor(hdc, kTextPrimary);
                SetBkColor(hdc, kBgSurface);
                return reinterpret_cast<LRESULT>(st->brush_surface);
            }
            break;
        }

        case WM_NOTIFY: {
            if (!st) break;
            auto* hdr = reinterpret_cast<NMHDR*>(lp);
            if (hdr->idFrom == IDC_LIST_FINDINGS) {
                if (hdr->code == LVN_ITEMCHANGED) {
                    auto* nmlv = reinterpret_cast<NMLISTVIEW*>(lp);
                    if ((nmlv->uNewState & LVIS_SELECTED) != 0) {
                        UpdateDetailsPanel(st, nmlv->iItem);
                    }
                } else if (hdr->code == NM_CUSTOMDRAW) {
                    auto* cd = reinterpret_cast<NMLVCUSTOMDRAW*>(lp);
                    if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) {
                        return CDRF_NOTIFYITEMDRAW;
                    }
                    if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) {
                        return CDRF_NOTIFYSUBITEMDRAW;
                    }
                    if (cd->nmcd.dwDrawStage == (CDDS_ITEMPREPAINT | CDDS_SUBITEM)) {
                        int row = static_cast<int>(cd->nmcd.dwItemSpec);
                        bool sel = (ListView_GetItemState(st->list_findings, row, LVIS_SELECTED) & LVIS_SELECTED) != 0;
                        COLORREF row_bg = sel ? RGB(39, 55, 80) : ((row % 2 == 0) ? kBgSurface : kBgSurfaceAlt);
                        cd->clrTextBk = row_bg;
                        if (cd->iSubItem == 0 && st->has_report &&
                            row >= 0 && static_cast<size_t>(row) < st->report.findings.size()) {
                            cd->clrText = SeverityColor(st->report.findings[static_cast<size_t>(row)].severity);
                        } else if (cd->iSubItem == 1 || cd->iSubItem == 5) {
                            cd->clrText = kTextSecondary;
                        } else {
                            cd->clrText = kTextPrimary;
                        }
                        return CDRF_NEWFONT;
                    }
                }
            }
            break;
        }

        case WM_COMMAND: {
            if (!st) break;
            switch (LOWORD(wp)) {
                case IDC_BTN_RESCAN: StartScan(st); break;
                case IDC_BTN_LOAD:   StartLoadProbe(st); break;
                case IDC_BTN_APPLY:  StartApplyMaxPerf(st); break;
                case IDC_BTN_EXPORT: ExportReportDialog(st); break;
                case IDC_BTN_COPY:   CopySummaryToClipboard(st); break;
                case IDC_BTN_ADMIN:  RelaunchAsAdmin(st); break;
                default: break;
            }
            return 0;
        }

        case WM_PLC_STATUS: {
            auto* s = reinterpret_cast<std::string*>(lp);
            if (st && s) {
                st->status_text = Utf8ToWide(*s);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            delete s;
            return 0;
        }

        case WM_PLC_SCAN_DONE: {
            auto* rep = reinterpret_cast<DiagnosticReport*>(lp);
            if (st && rep) {
                st->JoinWorker();
                st->report = std::move(*rep);
                st->has_report = true;
                st->busy = false;
                st->progress_pct = -1;
                st->status_text = L"Scan complete (" +
                                  std::to_wstring(st->report.findings.size()) +
                                  L" checks) at " + Utf8ToWide(st->report.timestamp_iso);
                PopulateFindingsList(st);
                SetButtonsEnabled(st, true);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            delete rep;
            return 0;
        }

        case WM_PLC_LOAD_PROGRESS: {
            auto* s = reinterpret_cast<std::string*>(lp);
            if (st) {
                st->progress_pct = static_cast<int>(wp);
                if (s && !s->empty()) {
                    st->status_text = Utf8ToWide(*s) + L" (" + std::to_wstring(st->progress_pct) + L"%)";
                }
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            delete s;
            return 0;
        }

        case WM_PLC_LOAD_DONE: {
            auto* rep = reinterpret_cast<DiagnosticReport*>(lp);
            if (st && rep) {
                st->JoinWorker();
                st->report = std::move(*rep);
                st->has_report = true;
                st->busy = false;
                st->progress_pct = -1;
                st->status_text = L"Load probe complete: " +
                                  Utf8ToWide(LoadClassificationToString(st->report.load_probe.classification));
                PopulateFindingsList(st);
                SetButtonsEnabled(st, true);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            delete rep;
            return 0;
        }

        case WM_PLC_APPLY_DONE: {
            auto* payload = reinterpret_cast<ApplyDonePayload*>(lp);
            if (st && payload) {
                st->JoinWorker();
                st->report = std::move(payload->scan_report);
                st->has_report = true;
                st->busy = false;
                st->progress_pct = -1;
                st->status_text = payload->apply_report.any_succeeded
                                      ? L"Max Performance applied & re-scanned."
                                      : L"Apply Max Perf finished — see details below.";
                PopulateFindingsList(st);
                SetButtonsEnabled(st, true);

                std::string raw_summary = payload->apply_report.FormatSummary();
                std::string crlf;
                crlf.reserve(raw_summary.size() + 32);
                for (char c : raw_summary) {
                    if (c == '\n') crlf += "\r\n";
                    else if (c != '\r') crlf += c;
                }
                SetWindowTextW(st->edit_details, Utf8ToWide(crlf).c_str());
                InvalidateRect(hwnd, nullptr, FALSE);

                if (payload->apply_report.any_access_denied && !st->report.identity.is_admin) {
                    MessageBoxW(
                        hwnd,
                        L"One or more Windows or OEM power-mode writes returned Access Denied.\n\n"
                        L"Click 'Relaunch as Admin' and try 'Apply Max Perf' again for full OEM WMI/driver access.",
                        L"Administrator Privileges Recommended",
                        MB_ICONINFORMATION | MB_OK);
                }
            }
            delete payload;
            return 0;
        }

        case WM_DESTROY: {
            if (st) {
                st->cancel_worker.store(true);
                st->JoinWorker();
                if (st->brush_surface) { DeleteObject(st->brush_surface); st->brush_surface = nullptr; }
                auto del = [](HFONT& f) { if (f) { DeleteObject(f); f = nullptr; } };
                del(st->font_title);
                del(st->font_sub);
                del(st->font_card_val);
                del(st->font_ui);
                del(st->font_small);
                del(st->font_bold);
            }
            PostQuitMessage(0);
            return 0;
        }

        default:
            break;
    }

    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

int RunGuiApp(HINSTANCE hInstance, int nCmdShow) {
    EnablePerMonitorDpi();

    INITCOMMONCONTROLSEX icc{};
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_LISTVIEW_CLASSES;
    InitCommonControlsEx(&icc);

    const wchar_t* kClassName = L"PowerLimitCheckWindowClass";
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_APP_ICON));
    wc.hIconSm = wc.hIcon;
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kClassName;
    if (!RegisterClassExW(&wc)) {
        return 1;
    }

    AppState state;
    HWND hwnd = CreateWindowExW(
        0,
        kClassName,
        L"PowerLimitCheck — Lenovo & ASUS Power Limit Detector",
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        960,
        700,
        nullptr,
        nullptr,
        hInstance,
        &state);
    if (!hwnd) {
        return 1;
    }

    // Scale initial size to current monitor DPI
    UINT dpi = QueryWindowDpi(hwnd);
    if (dpi != 96) {
        SetWindowPos(hwnd, nullptr, 0, 0,
                     MulDiv(960, static_cast<int>(dpi), 96),
                     MulDiv(700, static_cast<int>(dpi), 96),
                     SWP_NOMOVE | SWP_NOZORDER);
    }

    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}

} // namespace plc::win
