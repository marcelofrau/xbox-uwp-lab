#include "probe_common.hpp"
#include "uwp_bridge.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <fileapifromapp.h>
#include <memoryapi.h>

#include <cstring>
#include <sstream>
#include <string>
#include <vector>

namespace xbprobe {

namespace {

using FnGlobalMemoryStatusEx = BOOL(WINAPI*)(LPMEMORYSTATUSEX);
using FnGetLargePageMinimum = SIZE_T(WINAPI*)();

double ToMb(uint64_t bytes) {
    return static_cast<double>(bytes) / (1024.0 * 1024.0);
}

void TouchRegion(void* base, size_t size, size_t stride) {
    if (stride == 0) stride = 4096;
    volatile uint8_t* p = static_cast<volatile uint8_t*>(base);
    for (size_t off = 0; off < size; off += stride) {
        p[off] = static_cast<uint8_t>((off >> 12) & 0xFF);
    }
}

struct TouchCtx {
    void* base = nullptr;
    size_t size = 0;
    size_t stride = 4096;
};

void TouchSehedThunk(void* p) {
    auto* c = static_cast<TouchCtx*>(p);
    TouchRegion(c->base, c->size, c->stride);
}

} // namespace

std::string HandleMemoryInfo() {
    auto uwp = UwpGetMemoryStats();
    SYSTEM_INFO si{};
    GetNativeSystemInfo(&si);

    bool gms_avail = false;
    bool gms_ok = false;
    DWORD gms_err = 0;
    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof(ms);
    HMODULE kb = GetModuleHandleW(L"kernelbase.dll");
    if (kb) {
        auto fn = reinterpret_cast<FnGlobalMemoryStatusEx>(GetProcAddress(kb, "GlobalMemoryStatusEx"));
        if (fn) {
            gms_avail = true;
            gms_ok = fn(&ms) != FALSE;
            if (!gms_ok) gms_err = GetLastError();
        }
    }

    SIZE_T large_page_min = 0;
    if (kb) {
        auto fn = reinterpret_cast<FnGetLargePageMinimum>(GetProcAddress(kb, "GetLargePageMinimum"));
        if (fn) large_page_min = fn();
    }

    std::ostringstream os;
    os << "{\"ok\":true"
       << ",\"memory_manager\":{\"usage_bytes\":" << uwp.usage_bytes
       << ",\"usage_mb\":" << ToMb(uwp.usage_bytes)
       << ",\"limit_bytes\":" << uwp.limit_bytes
       << ",\"limit_mb\":" << ToMb(uwp.limit_bytes)
       << ",\"level\":" << uwp.usage_level << "}"
       << ",\"system_info\":{\"page_size\":" << si.dwPageSize
       << ",\"alloc_granularity\":" << si.dwAllocationGranularity
       << ",\"min_app_addr\":\"" << HexU64(reinterpret_cast<uintptr_t>(si.lpMinimumApplicationAddress)) << "\""
       << ",\"max_app_addr\":\"" << HexU64(reinterpret_cast<uintptr_t>(si.lpMaximumApplicationAddress)) << "\""
       << ",\"large_page_minimum\":" << static_cast<uint64_t>(large_page_min) << "}"
       << ",\"global_memory_status\":{\"available\":" << (gms_avail ? "true" : "false")
       << ",\"ok\":" << (gms_ok ? "true" : "false")
       << ",\"last_error\":" << gms_err
       << ",\"memory_load_pct\":" << ms.dwMemoryLoad
       << ",\"total_phys_mb\":" << ToMb(ms.ullTotalPhys)
       << ",\"avail_phys_mb\":" << ToMb(ms.ullAvailPhys)
       << ",\"total_pagefile_mb\":" << ToMb(ms.ullTotalPageFile)
       << ",\"avail_pagefile_mb\":" << ToMb(ms.ullAvailPageFile)
       << ",\"total_virtual_mb\":" << ToMb(ms.ullTotalVirtual)
       << ",\"avail_virtual_mb\":" << ToMb(ms.ullAvailVirtual) << "}}";
    return os.str();
}

std::string HandleMemoryLimit(const std::string& body) {
    int64_t req_mb = JsonGetInt(body, "request_mb", 8192);
    if (req_mb < 64) req_mb = 64;
    if (req_mb > 65536) req_mb = 65536;

    uint64_t req_bytes = static_cast<uint64_t>(req_mb) * 1024ULL * 1024ULL;
    uint64_t before = 0, after = 0;
    bool accepted = UwpTrySetMemoryLimit(req_bytes, &before, &after);
    auto stats = UwpGetMemoryStats();

    LogInfo("mem", "TrySetAppMemoryUsageLimit(" + std::to_string(req_mb) + " MB) -> " +
            (accepted ? "ACCEPTED" : "REJECTED") + " after=" + std::to_string(static_cast<uint64_t>(ToMb(after))) + " MB");

    std::ostringstream os;
    os << "{\"ok\":true"
       << ",\"requested_mb\":" << req_mb
       << ",\"accepted\":" << (accepted ? "true" : "false")
       << ",\"before_limit_mb\":" << ToMb(before)
       << ",\"after_limit_mb\":" << ToMb(after)
       << ",\"current_usage_mb\":" << ToMb(stats.usage_bytes)
       << ",\"level\":" << stats.usage_level << "}";
    return os.str();
}

std::string HandleMemorySweep(const std::string& body) {
    std::string mode = JsonGetString(body, "mode", "commit_touched");
    int64_t step_mb = JsonGetInt(body, "step_mb", 64);
    int64_t max_mb = JsonGetInt(body, "max_mb", 6144);
    int64_t touch_stride = JsonGetInt(body, "touch_stride", 4096);
    bool rolling_file_view = JsonGetBool(body, "rolling_view", false);
    std::string file_path = JsonGetString(body, "path", "");

    if (step_mb < 1) step_mb = 1;
    if (step_mb > 1024) step_mb = 1024;
    if (max_mb < step_mb) max_mb = step_mb;
    if (max_mb > 32768) max_mb = 32768;
    if (touch_stride < 64) touch_stride = 4096;

    const size_t step_bytes = static_cast<size_t>(step_mb) * 1024ULL * 1024ULL;
    const size_t max_steps = static_cast<size_t>(max_mb / step_mb);
    const auto before = UwpGetMemoryStats();

    uint64_t total_mb = 0;
    DWORD fail_error = 0;
    uint32_t seh_exc = 0;
    std::string fail_stage = "completed_max";

    struct StepSample {
        uint64_t total_mb;
        double usage_mb;
        double limit_mb;
        int level;
    };
    std::vector<StepSample> samples;

    auto record_sample = [&](size_t idx) {
        // Record every ~256 MB (or first/last few steps) to keep JSON compact.
        if (idx < 4 || (total_mb % 256 == 0)) {
            auto cur = UwpGetMemoryStats();
            samples.push_back({total_mb, ToMb(cur.usage_bytes), ToMb(cur.limit_bytes), cur.usage_level});
        }
    };

    if (mode == "reserve" || mode == "commit_untouched" || mode == "commit_touched") {
        std::vector<void*> ptrs;
        ptrs.reserve(max_steps);
        const DWORD alloc_type = (mode == "reserve") ? MEM_RESERVE : (MEM_RESERVE | MEM_COMMIT);
        const DWORD prot = (mode == "reserve") ? PAGE_NOACCESS : PAGE_READWRITE;

        for (size_t i = 0; i < max_steps; ++i) {
            void* p = VirtualAllocFromApp(nullptr, step_bytes, alloc_type, prot);
            if (!p) {
                fail_error = GetLastError();
                fail_stage = "VirtualAllocFromApp";
                break;
            }
            ptrs.push_back(p);
            if (mode == "commit_touched") {
                TouchCtx tctx{p, step_bytes, static_cast<size_t>(touch_stride)};
                if (!RunSehed(TouchSehedThunk, &tctx, &seh_exc)) {
                    fail_stage = "touch_seh";
                    break;
                }
            }
            total_mb += static_cast<uint64_t>(step_mb);
            record_sample(i);
        }

        auto peak = UwpGetMemoryStats();
        for (void* p : ptrs) VirtualFree(p, 0, MEM_RELEASE);
        auto after = UwpGetMemoryStats();

        std::ostringstream os;
        os << "{\"ok\":true,\"mode\":\"" << JsonEscape(mode) << "\""
           << ",\"step_mb\":" << step_mb << ",\"max_mb\":" << max_mb
           << ",\"reached_mb\":" << total_mb
           << ",\"stop_reason\":\"" << JsonEscape(fail_stage) << "\""
           << ",\"last_error\":" << fail_error
           << ",\"seh_exception\":\"" << HexU32(seh_exc) << "\""
           << ",\"before_usage_mb\":" << ToMb(before.usage_bytes)
           << ",\"peak_usage_mb\":" << ToMb(peak.usage_bytes)
           << ",\"after_usage_mb\":" << ToMb(after.usage_bytes)
           << ",\"limit_mb\":" << ToMb(peak.limit_bytes)
           << ",\"samples\":[";
        for (size_t i = 0; i < samples.size(); ++i) {
            if (i > 0) os << ',';
            os << "{\"alloc_mb\":" << samples[i].total_mb
               << ",\"usage_mb\":" << samples[i].usage_mb
               << ",\"limit_mb\":" << samples[i].limit_mb
               << ",\"level\":" << samples[i].level << "}";
        }
        os << "]}";
        return os.str();
    }

    if (mode == "pagefile_map") {
        struct MapItem { HANDLE h; void* v; };
        std::vector<MapItem> items;
        items.reserve(max_steps);

        for (size_t i = 0; i < max_steps; ++i) {
            HANDLE h = CreateFileMappingFromApp(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE | SEC_COMMIT, step_bytes, nullptr);
            if (!h) {
                fail_error = GetLastError();
                fail_stage = "CreateFileMappingFromApp";
                break;
            }
            void* v = MapViewOfFileFromApp(h, FILE_MAP_ALL_ACCESS, 0, step_bytes);
            if (!v) {
                fail_error = GetLastError();
                fail_stage = "MapViewOfFileFromApp";
                CloseHandle(h);
                break;
            }
            items.push_back({h, v});
            TouchCtx tctx{v, step_bytes, static_cast<size_t>(touch_stride)};
            if (!RunSehed(TouchSehedThunk, &tctx, &seh_exc)) {
                fail_stage = "touch_seh";
                break;
            }
            total_mb += static_cast<uint64_t>(step_mb);
            record_sample(i);
        }

        auto peak = UwpGetMemoryStats();
        for (auto& it : items) {
            UnmapViewOfFile(it.v);
            CloseHandle(it.h);
        }
        auto after = UwpGetMemoryStats();

        std::ostringstream os;
        os << "{\"ok\":true,\"mode\":\"pagefile_map\""
           << ",\"step_mb\":" << step_mb << ",\"max_mb\":" << max_mb
           << ",\"reached_mb\":" << total_mb
           << ",\"stop_reason\":\"" << JsonEscape(fail_stage) << "\""
           << ",\"last_error\":" << fail_error
           << ",\"seh_exception\":\"" << HexU32(seh_exc) << "\""
           << ",\"before_usage_mb\":" << ToMb(before.usage_bytes)
           << ",\"peak_usage_mb\":" << ToMb(peak.usage_bytes)
           << ",\"after_usage_mb\":" << ToMb(after.usage_bytes)
           << ",\"limit_mb\":" << ToMb(peak.limit_bytes)
           << ",\"samples\":[";
        for (size_t i = 0; i < samples.size(); ++i) {
            if (i > 0) os << ',';
            os << "{\"alloc_mb\":" << samples[i].total_mb
               << ",\"usage_mb\":" << samples[i].usage_mb
               << ",\"limit_mb\":" << samples[i].limit_mb
               << ",\"level\":" << samples[i].level << "}";
        }
        os << "]}";
        return os.str();
    }

    if (mode == "file_map") {
        // Tests whether disk-backed MapViewOfFileFromApp counts against the 5 GB AppMemoryUsageLimit!
        auto paths = UwpGetPaths();
        if (file_path.empty()) file_path = paths.temp_folder + "\\xbprobe_mmap_test.bin";
        std::wstring wpath = Utf8ToWide(file_path);

        const uint64_t total_file_bytes = static_cast<uint64_t>(max_mb) * 1024ULL * 1024ULL;
        HANDLE hf = CreateFile2FromAppW(wpath.c_str(), GENERIC_READ | GENERIC_WRITE,
                                        FILE_SHARE_READ | FILE_SHARE_WRITE, CREATE_ALWAYS, nullptr);
        if (hf == INVALID_HANDLE_VALUE) {
            DWORD err = GetLastError();
            return "{\"ok\":false,\"mode\":\"file_map\",\"stage\":\"CreateFile2FromAppW\",\"path\":\"" +
                   JsonEscape(file_path) + "\",\"last_error\":" + std::to_string(err) + "}";
        }

        LARGE_INTEGER fsz{};
        fsz.QuadPart = static_cast<LONGLONG>(total_file_bytes);
        if (!SetFilePointerEx(hf, fsz, nullptr, FILE_BEGIN) || !SetEndOfFile(hf)) {
            DWORD err = GetLastError();
            CloseHandle(hf);
            DeleteFileFromAppW(wpath.c_str());
            return "{\"ok\":false,\"mode\":\"file_map\",\"stage\":\"SetEndOfFile\",\"path\":\"" +
                   JsonEscape(file_path) + "\",\"target_mb\":" + std::to_string(max_mb) +
                   ",\"last_error\":" + std::to_string(err) + "}";
        }

        HANDLE hm = CreateFileMappingFromApp(hf, nullptr, PAGE_READWRITE, total_file_bytes, nullptr);
        if (!hm) {
            DWORD err = GetLastError();
            CloseHandle(hf);
            DeleteFileFromAppW(wpath.c_str());
            return "{\"ok\":false,\"mode\":\"file_map\",\"stage\":\"CreateFileMappingFromApp\",\"path\":\"" +
                   JsonEscape(file_path) + "\",\"target_mb\":" + std::to_string(max_mb) +
                   ",\"last_error\":" + std::to_string(err) + "}";
        }

        std::vector<void*> views;
        if (!rolling_file_view) views.reserve(max_steps);

        for (size_t i = 0; i < max_steps; ++i) {
            uint64_t off = static_cast<uint64_t>(i) * step_bytes;
            void* v = MapViewOfFileFromApp(hm, FILE_MAP_READ | FILE_MAP_WRITE, off, step_bytes);
            if (!v) {
                fail_error = GetLastError();
                fail_stage = "MapViewOfFileFromApp";
                break;
            }
            TouchCtx tctx{v, step_bytes, static_cast<size_t>(touch_stride)};
            if (!RunSehed(TouchSehedThunk, &tctx, &seh_exc)) {
                fail_stage = "touch_seh";
                UnmapViewOfFile(v);
                break;
            }
            total_mb += static_cast<uint64_t>(step_mb);
            record_sample(i);

            if (rolling_file_view) {
                UnmapViewOfFile(v);
            } else {
                views.push_back(v);
            }
        }

        auto peak = UwpGetMemoryStats();
        for (void* v : views) UnmapViewOfFile(v);
        CloseHandle(hm);
        CloseHandle(hf);
        DeleteFileFromAppW(wpath.c_str());
        auto after = UwpGetMemoryStats();

        std::ostringstream os;
        os << "{\"ok\":true,\"mode\":\"file_map\",\"rolling_view\":" << (rolling_file_view ? "true" : "false")
           << ",\"path\":\"" << JsonEscape(file_path) << "\""
           << ",\"step_mb\":" << step_mb << ",\"max_mb\":" << max_mb
           << ",\"reached_mb\":" << total_mb
           << ",\"stop_reason\":\"" << JsonEscape(fail_stage) << "\""
           << ",\"last_error\":" << fail_error
           << ",\"seh_exception\":\"" << HexU32(seh_exc) << "\""
           << ",\"before_usage_mb\":" << ToMb(before.usage_bytes)
           << ",\"peak_usage_mb\":" << ToMb(peak.usage_bytes)
           << ",\"after_usage_mb\":" << ToMb(after.usage_bytes)
           << ",\"limit_mb\":" << ToMb(peak.limit_bytes)
           << ",\"samples\":[";
        for (size_t i = 0; i < samples.size(); ++i) {
            if (i > 0) os << ',';
            os << "{\"alloc_mb\":" << samples[i].total_mb
               << ",\"usage_mb\":" << samples[i].usage_mb
               << ",\"limit_mb\":" << samples[i].limit_mb
               << ",\"level\":" << samples[i].level << "}";
        }
        os << "]}";
        return os.str();
    }

    return "{\"ok\":false,\"error\":\"unknown_mode\",\"supported\":[\"reserve\",\"commit_untouched\",\"commit_touched\",\"pagefile_map\",\"file_map\"]}";
}

std::string HandleMemoryApis() {
    std::ostringstream os;
    os << "{\"ok\":true";

    // 1. VirtualAlloc2FromApp placeholder + split + MapViewOfFile3FromApp aliasing test
    {
        constexpr size_t kViewSz = 64 * 1024;
        void* ph = VirtualAlloc2FromApp(nullptr, nullptr, kViewSz * 2,
                                        MEM_RESERVE | MEM_RESERVE_PLACEHOLDER, PAGE_NOACCESS, nullptr, 0);
        DWORD ph_err = ph ? 0 : GetLastError();
        bool split_ok = false;
        DWORD split_err = 0;
        bool alias_ok = false;
        DWORD alias_err = 0;
        uint32_t alias_readback = 0;

        if (ph) {
            split_ok = VirtualFree(ph, kViewSz, MEM_RELEASE | MEM_PRESERVE_PLACEHOLDER) != FALSE;
            if (!split_ok) split_err = GetLastError();
            if (split_ok) {
                HANDLE hm = CreateFileMappingFromApp(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, kViewSz, nullptr);
                if (hm) {
                    void* v1 = MapViewOfFile3FromApp(hm, nullptr, ph, 0, kViewSz, MEM_REPLACE_PLACEHOLDER, PAGE_READWRITE, nullptr, 0);
                    void* v2 = MapViewOfFile3FromApp(hm, nullptr, static_cast<uint8_t*>(ph) + kViewSz, 0, kViewSz, MEM_REPLACE_PLACEHOLDER, PAGE_READWRITE, nullptr, 0);
                    if (v1 && v2) {
                        *static_cast<volatile uint32_t*>(v1) = 0xDEADBEEF;
                        alias_readback = *static_cast<volatile uint32_t*>(v2);
                        alias_ok = (alias_readback == 0xDEADBEEF);
                    } else {
                        alias_err = GetLastError();
                    }
                    if (v1) UnmapViewOfFile(v1); else VirtualFree(ph, 0, MEM_RELEASE);
                    if (v2) UnmapViewOfFile(v2); else VirtualFree(static_cast<uint8_t*>(ph) + kViewSz, 0, MEM_RELEASE);
                    CloseHandle(hm);
                } else {
                    alias_err = GetLastError();
                    VirtualFree(ph, 0, MEM_RELEASE);
                    VirtualFree(static_cast<uint8_t*>(ph) + kViewSz, 0, MEM_RELEASE);
                }
            } else {
                VirtualFree(ph, 0, MEM_RELEASE);
            }
        }
        os << ",\"placeholder_aliasing\":{\"reserve_ok\":" << (ph ? "true" : "false")
           << ",\"reserve_err\":" << ph_err
           << ",\"split_ok\":" << (split_ok ? "true" : "false")
           << ",\"split_err\":" << split_err
           << ",\"alias_ok\":" << (alias_ok ? "true" : "false")
           << ",\"alias_err\":" << alias_err
           << ",\"readback\":\"" << HexU32(alias_readback) << "\"}";
    }

    // 2. Large pages
    {
        void* lp = VirtualAllocFromApp(nullptr, 2 * 1024 * 1024, MEM_RESERVE | MEM_COMMIT | MEM_LARGE_PAGES, PAGE_READWRITE);
        DWORD err = lp ? 0 : GetLastError();
        if (lp) VirtualFree(lp, 0, MEM_RELEASE);
        os << ",\"large_pages\":{\"ok\":" << (lp ? "true" : "false") << ",\"last_error\":" << err << "}";
    }

    // 3. Offer / Reclaim / DiscardVirtualMemory
    {
        void* p = VirtualAllocFromApp(nullptr, 64 * 1024, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        DWORD offer_rc = 999999, reclaim_rc = 999999, discard_rc = 999999;
        if (p) {
            static_cast<uint8_t*>(p)[0] = 0x42;
            offer_rc = OfferVirtualMemory(p, 64 * 1024, VmOfferPriorityNormal);
            reclaim_rc = ReclaimVirtualMemory(p, 64 * 1024);
            discard_rc = DiscardVirtualMemory(p, 64 * 1024);
            VirtualFree(p, 0, MEM_RELEASE);
        }
        os << ",\"vm_hints\":{\"offer_rc\":" << offer_rc
           << ",\"reclaim_rc\":" << reclaim_rc
           << ",\"discard_rc\":" << discard_rc << "}";
    }

    // 4. W^X RW->RX, RX->RW, and Dual-View RW/RX check
    {
        bool rw_to_rx = false, rx_to_rw = false;
        DWORD err_rx = 0, err_rw = 0;
        void* p = VirtualAllocFromApp(nullptr, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (p) {
            ULONG oldp = 0;
            rw_to_rx = VirtualProtectFromApp(p, 4096, PAGE_EXECUTE_READ, &oldp) != FALSE;
            if (!rw_to_rx) err_rx = GetLastError();
            if (rw_to_rx) {
                rx_to_rw = VirtualProtectFromApp(p, 4096, PAGE_READWRITE, &oldp) != FALSE;
                if (!rx_to_rw) err_rw = GetLastError();
            }
            VirtualFree(p, 0, MEM_RELEASE);
        }

        bool dual_ok = false;
        DWORD dual_err = 0;
        HANDLE hm = CreateFileMappingFromApp(INVALID_HANDLE_VALUE, nullptr, PAGE_EXECUTE_READWRITE | SEC_COMMIT, 65536, nullptr);
        if (hm) {
            void* rw = MapViewOfFileFromApp(hm, FILE_MAP_ALL_ACCESS, 0, 65536);
            void* rx = MapViewOfFileFromApp(hm, FILE_MAP_EXECUTE | FILE_MAP_READ, 0, 65536);
            if (rw && rx) {
                dual_ok = true;
            } else {
                dual_err = GetLastError();
            }
            if (rw) UnmapViewOfFile(rw);
            if (rx) UnmapViewOfFile(rx);
            CloseHandle(hm);
        } else {
            dual_err = GetLastError();
        }

        os << ",\"wx\":{\"rw_to_rx\":" << (rw_to_rx ? "true" : "false")
           << ",\"rw_to_rx_err\":" << err_rx
           << ",\"rx_to_rw\":" << (rx_to_rw ? "true" : "false")
           << ",\"rx_to_rw_err\":" << err_rw
           << ",\"dual_view_ok\":" << (dual_ok ? "true" : "false")
           << ",\"dual_view_err\":" << dual_err << "}";
    }

    os << "}";
    return os.str();
}

} // namespace xbprobe
