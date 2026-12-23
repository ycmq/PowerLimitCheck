#include "probes.h"
#include "win_common.h"
#include "../core/decoders.h"

#include <algorithm>
#include <vector>

namespace plc::win {

namespace {

using EvtHandle = HANDLE;
constexpr DWORD kEvtQueryChannelPath = 0x1;
constexpr DWORD kEvtQueryReverseDirection = 0x200;
constexpr DWORD kEvtRenderEventXml = 1;

using EvtQueryFn = EvtHandle(WINAPI*)(EvtHandle Session, LPCWSTR Path, LPCWSTR Query, DWORD Flags);
using EvtNextFn = BOOL(WINAPI*)(EvtHandle ResultSet, DWORD EventsSize, EvtHandle* Events, DWORD Timeout, DWORD Flags, PDWORD Returned);
using EvtRenderFn = BOOL(WINAPI*)(EvtHandle Context, EvtHandle Fragment, DWORD Flags, DWORD BufferSize, PVOID Buffer, PDWORD BufferUsed, PDWORD PropertyCount);
using EvtCloseFn = BOOL(WINAPI*)(EvtHandle Object);

struct WevtApi {
    HMODULE mod = nullptr;
    EvtQueryFn query = nullptr;
    EvtNextFn next = nullptr;
    EvtRenderFn render = nullptr;
    EvtCloseFn close = nullptr;

    bool Load() {
        mod = LoadSystemDll(L"wevtapi.dll");
        if (!mod) return false;
        query = GetDllProc<EvtQueryFn>(mod, "EvtQuery");
        next = GetDllProc<EvtNextFn>(mod, "EvtNext");
        render = GetDllProc<EvtRenderFn>(mod, "EvtRender");
        close = GetDllProc<EvtCloseFn>(mod, "EvtClose");
        return query && next && render && close;
    }

    ~WevtApi() {
        if (mod) FreeLibrary(mod);
    }
};

std::string RenderEventXml(const WevtApi& api, EvtHandle ev) {
    DWORD used = 0;
    DWORD prop_count = 0;
    api.render(nullptr, ev, kEvtRenderEventXml, 0, nullptr, &used, &prop_count);
    if (used == 0 || used > 262144) return {};
    std::vector<wchar_t> buf(used / sizeof(wchar_t) + 2, L'\0');
    if (!api.render(nullptr, ev, kEvtRenderEventXml, used, buf.data(), &used, &prop_count)) {
        return {};
    }
    return WidePtrToUtf8(buf.data());
}

std::vector<std::string> QuerySystemEventsXml(const WevtApi& api, const wchar_t* xpath, size_t max_events, bool& ok) {
    std::vector<std::string> xmls;
    EvtHandle hq = api.query(nullptr, L"System", xpath, kEvtQueryChannelPath | kEvtQueryReverseDirection);
    if (!hq) {
        DWORD err = GetLastError();
        // ERROR_EVT_CHANNEL_NOT_FOUND or access denied -> leave ok false
        ok = (err == 0);
        return xmls;
    }
    ok = true;

    EvtHandle batch[32];
    while (xmls.size() < max_events) {
        DWORD returned = 0;
        if (!api.next(hq, 32, batch, 1000, 0, &returned) || returned == 0) {
            break;
        }
        for (DWORD i = 0; i < returned; ++i) {
            if (xmls.size() < max_events) {
                std::string xml = RenderEventXml(api, batch[i]);
                if (!xml.empty()) xmls.push_back(std::move(xml));
            }
            api.close(batch[i]);
        }
    }
    api.close(hq);
    return xmls;
}

} // namespace

EventLogSummary CollectEventLogSummary() {
    EventLogSummary summary;
    WevtApi api;
    if (!api.Load()) {
        return summary;
    }

    // 7 days = 604800000 ms
    bool ok_boot = false;
    auto boot_xmls = QuerySystemEventsXml(
        api,
        L"*[System[Provider[@Name='Microsoft-Windows-Kernel-General'] and EventID=12 and TimeCreated[timediff(@SystemTime) <= 604800000]]]",
        200,
        ok_boot);

    bool ok_e37 = false;
    auto e37_xmls = QuerySystemEventsXml(
        api,
        L"*[System[Provider[@Name='Microsoft-Windows-Kernel-Processor-Power'] and EventID=37 and TimeCreated[timediff(@SystemTime) <= 604800000]]]",
        200,
        ok_e37);

    summary.access_ok = ok_boot || ok_e37;

    std::vector<int64_t> boot_epochs;
    for (const auto& xml : boot_xmls) {
        if (auto ts = ParseEventXmlTimestampEpochSec(xml)) {
            boot_epochs.push_back(*ts);
        }
    }
    summary.boot_count_7d = static_cast<int>(boot_epochs.size());

    std::vector<Event37Record> all_e37;
    for (const auto& xml : e37_xmls) {
        Event37Record rec;
        if (auto iso = ExtractEventXmlTimestampIso(xml)) {
            rec.timestamp_iso = *iso;
            rec.timestamp_epoch_sec = ParseIsoUtcToEpochSec(*iso).value_or(0);
        }
        rec.duration_sec = ParseEvent37DurationSec(xml).value_or(0);
        all_e37.push_back(std::move(rec));
    }

    summary.total_event37_count = static_cast<int>(all_e37.size());
    auto filtered = FilterPostBootEvent37s(all_e37, boot_epochs, 600);
    summary.post_boot_event37_count = static_cast<int>(filtered.size());

    int64_t newest_ts = 0;
    for (const auto& rec : filtered) {
        if (rec.duration_sec > summary.max_duration_sec) {
            summary.max_duration_sec = rec.duration_sec;
        }
        if (rec.timestamp_epoch_sec > newest_ts) {
            newest_ts = rec.timestamp_epoch_sec;
            summary.most_recent_timestamp = rec.timestamp_iso;
        }
    }
    return summary;
}

} // namespace plc::win
