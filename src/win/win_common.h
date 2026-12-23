#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif

#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string>

namespace plc::win {

inline std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int needed = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()),
                                     nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()),
                        out.data(), needed, nullptr, nullptr);
    return out;
}

inline std::string WidePtrToUtf8(const wchar_t* w) {
    if (!w || !*w) return {};
    return WideToUtf8(std::wstring(w));
}

inline std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int needed = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()),
                                     nullptr, 0);
    if (needed <= 0) return {};
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()),
                        out.data(), needed);
    return out;
}

inline std::string GuidToString(const GUID& g) {
    char buf[64];
    std::snprintf(buf, sizeof(buf),
                  "%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x",
                  static_cast<unsigned long>(g.Data1),
                  static_cast<unsigned int>(g.Data2),
                  static_cast<unsigned int>(g.Data3),
                  static_cast<unsigned int>(g.Data4[0]),
                  static_cast<unsigned int>(g.Data4[1]),
                  static_cast<unsigned int>(g.Data4[2]),
                  static_cast<unsigned int>(g.Data4[3]),
                  static_cast<unsigned int>(g.Data4[4]),
                  static_cast<unsigned int>(g.Data4[5]),
                  static_cast<unsigned int>(g.Data4[6]),
                  static_cast<unsigned int>(g.Data4[7]));
    return std::string(buf);
}

inline std::string FormatNowIsoUtc() {
    SYSTEMTIME st{};
    GetSystemTime(&st);
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%04u-%02u-%02uT%02u:%02u:%02uZ",
                  st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    return std::string(buf);
}

inline HMODULE LoadSystemDll(const wchar_t* dll_name) {
    return LoadLibraryExW(dll_name, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
}

template <typename Fn>
inline Fn GetDllProc(HMODULE mod, const char* name) {
    if (!mod) return nullptr;
    FARPROC sym = GetProcAddress(mod, name);
    Fn fn = nullptr;
    if (sym) {
        std::memcpy(&fn, &sym, sizeof(fn));
    }
    return fn;
}

inline std::optional<std::string> ReadRegString(HKEY root, const wchar_t* subkey, const wchar_t* value_name) {
    HKEY hkey = nullptr;
    if (RegOpenKeyExW(root, subkey, 0, KEY_READ | KEY_WOW64_64KEY, &hkey) != ERROR_SUCCESS) {
        return std::nullopt;
    }
    DWORD type = 0;
    DWORD size = 0;
    LONG rc = RegQueryValueExW(hkey, value_name, nullptr, &type, nullptr, &size);
    if (rc != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ) || size == 0) {
        RegCloseKey(hkey);
        return std::nullopt;
    }
    std::wstring buf(size / sizeof(wchar_t) + 1, L'\0');
    rc = RegQueryValueExW(hkey, value_name, nullptr, &type,
                          reinterpret_cast<LPBYTE>(buf.data()), &size);
    RegCloseKey(hkey);
    if (rc != ERROR_SUCCESS) {
        return std::nullopt;
    }
    // Strip trailing NULs
    while (!buf.empty() && buf.back() == L'\0') {
        buf.pop_back();
    }
    return WideToUtf8(buf);
}

inline std::optional<uint32_t> ReadRegDword(HKEY root, const wchar_t* subkey, const wchar_t* value_name) {
    HKEY hkey = nullptr;
    if (RegOpenKeyExW(root, subkey, 0, KEY_READ | KEY_WOW64_64KEY, &hkey) != ERROR_SUCCESS) {
        return std::nullopt;
    }
    DWORD type = 0;
    DWORD val = 0;
    DWORD size = sizeof(val);
    LONG rc = RegQueryValueExW(hkey, value_name, nullptr, &type,
                               reinterpret_cast<LPBYTE>(&val), &size);
    RegCloseKey(hkey);
    if (rc != ERROR_SUCCESS || type != REG_DWORD || size != sizeof(val)) {
        return std::nullopt;
    }
    return static_cast<uint32_t>(val);
}

inline bool RegKeyExists(HKEY root, const wchar_t* subkey) {
    HKEY hkey = nullptr;
    if (RegOpenKeyExW(root, subkey, 0, KEY_READ | KEY_WOW64_64KEY, &hkey) != ERROR_SUCCESS) {
        return false;
    }
    RegCloseKey(hkey);
    return true;
}

} // namespace plc::win
