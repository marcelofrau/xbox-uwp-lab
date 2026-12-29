#include "probe_common.hpp"
#include "uwp_bridge.hpp"

// Phase 2 ">5 GB effective RAM" exploration probes (/api/probe/memory/x).
// Every test only uses documented/sanctioned user-mode APIs (resolved dynamically
// where the UWP import partition omits them) and reports raw measurements.
//
//   test=vm        : who else lives inside the 5,120 MB VM (perf info, process list, file cache)
//   test=commit    : at the private-commit ceiling, can pagefile sections / dirty file views still grow?
//   test=alias     : dedup feasibility - map one 64 KB chunk into N placeholder slots (view quota + cost)
//   test=quota     : is the 1,024 MB view quota per section or per process? does unmap refund it?
//   test=compress  : ntdll RtlCompressBuffer (XPRESS / XPRESS_HUFF / LZNT1) ratio + speed on realistic data
//   test=io        : unbuffered overlapped NVMe reads at QD 1..32 + IoRing capability query

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <fileapifromapp.h>
#include <memoryapi.h>
#include <d3d12.h>
#include <wrl/client.h>
#include <algorithm>
#include <cstring>
#include <sstream>
#include <string>
#include <vector>

namespace xbprobe {

namespace {

constexpr size_t kMB = 1024ull * 1024ull;
constexpr size_t kChunk = 64 * 1024;

double UsageMb() { return static_cast<double>(UwpGetMemoryStats().usage_bytes) / kMB; }

FARPROC KbProc(const char* name) {
    HMODULE kb = GetModuleHandleW(L"kernelbase.dll");
    return kb ? GetProcAddress(kb, name) : nullptr;
}
FARPROC NtProc(const char* name) {
    HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    return nt ? GetProcAddress(nt, name) : nullptr;
}

uint64_t XorShift(uint64_t& s) {
    s ^= s << 13; s ^= s >> 7; s ^= s << 17;
    return s;
}

// ---------------------------------------------------------------- perf info
struct PerfInfoMini {
    DWORD cb;
    SIZE_T CommitTotal, CommitLimit, CommitPeak, PhysicalTotal, PhysicalAvailable,
        SystemCache, KernelTotal, KernelPaged, KernelNonpaged, PageSize;
    DWORD HandleCount, ProcessCount, ThreadCount;
};

struct ProcMemCountersEx2Mini {
    DWORD cb;
    DWORD PageFaultCount;
    SIZE_T PeakWorkingSetSize, WorkingSetSize, QuotaPeakPagedPoolUsage, QuotaPagedPoolUsage,
        QuotaPeakNonPagedPoolUsage, QuotaNonPagedPoolUsage, PagefileUsage, PeakPagefileUsage,
        PrivateUsage, PrivateWorkingSetSize, SharedCommitUsage;
};

std::string PerfInfoJson() {
    std::ostringstream os;
    using FnPerf = BOOL(WINAPI*)(PerfInfoMini*, DWORD);
    auto fn = reinterpret_cast<FnPerf>(KbProc("K32GetPerformanceInfo"));
    PerfInfoMini pi{};
    pi.cb = sizeof(pi);
    BOOL ok = fn ? fn(&pi, sizeof(pi)) : FALSE;
    DWORD err = ok ? 0 : GetLastError();
    double pg = static_cast<double>(pi.PageSize ? pi.PageSize : 4096) / kMB;
    os << "{\"available\":" << (fn ? "true" : "false") << ",\"ok\":" << (ok ? "true" : "false")
       << ",\"err\":" << err
       << ",\"commit_total_mb\":" << pi.CommitTotal * pg
       << ",\"commit_limit_mb\":" << pi.CommitLimit * pg
       << ",\"commit_peak_mb\":" << pi.CommitPeak * pg
       << ",\"physical_total_mb\":" << pi.PhysicalTotal * pg
       << ",\"physical_available_mb\":" << pi.PhysicalAvailable * pg
       << ",\"system_cache_mb\":" << pi.SystemCache * pg
       << ",\"kernel_total_mb\":" << pi.KernelTotal * pg
       << ",\"kernel_paged_mb\":" << pi.KernelPaged * pg
       << ",\"kernel_nonpaged_mb\":" << pi.KernelNonpaged * pg
       << ",\"handles\":" << pi.HandleCount
       << ",\"processes\":" << pi.ProcessCount
       << ",\"threads\":" << pi.ThreadCount << "}";
    return os.str();
}

std::string ProcMemJson() {
    std::ostringstream os;
    using FnPmi = BOOL(WINAPI*)(HANDLE, void*, DWORD);
    auto fn = reinterpret_cast<FnPmi>(KbProc("K32GetProcessMemoryInfo"));
    ProcMemCountersEx2Mini c{};
    c.cb = sizeof(c);
    BOOL ok = fn ? fn(GetCurrentProcess(), &c, sizeof(c)) : FALSE;
    DWORD err = ok ? 0 : GetLastError();
    os << "{\"ok\":" << (ok ? "true" : "false") << ",\"err\":" << err
       << ",\"working_set_mb\":" << static_cast<double>(c.WorkingSetSize) / kMB
       << ",\"peak_working_set_mb\":" << static_cast<double>(c.PeakWorkingSetSize) / kMB
       << ",\"private_commit_mb\":" << static_cast<double>(c.PrivateUsage) / kMB
       << ",\"private_ws_mb\":" << static_cast<double>(c.PrivateWorkingSetSize) / kMB
       << ",\"shared_commit_mb\":" << static_cast<double>(c.SharedCommitUsage) / kMB
       << ",\"page_faults\":" << c.PageFaultCount << "}";
    return os.str();
}

// ---------------------------------------------------------------- test=vm
std::string TestVm() {
    std::ostringstream os;
    os << "{\"ok\":true,\"test\":\"vm\",\"app_usage_mb\":" << UsageMb()
       << ",\"perf\":" << PerfInfoJson() << ",\"process_mem\":" << ProcMemJson();

    // Windows file cache size (kernelbase export, read-only).
    {
        using FnCache = BOOL(WINAPI*)(PSIZE_T, PSIZE_T, PDWORD);
        auto fn = reinterpret_cast<FnCache>(KbProc("GetSystemFileCacheSize"));
        SIZE_T mn = 0, mx = 0; DWORD fl = 0;
        BOOL ok = fn ? fn(&mn, &mx, &fl) : FALSE;
        os << ",\"file_cache\":{\"ok\":" << (ok ? "true" : "false") << ",\"err\":" << (ok ? 0 : GetLastError())
           << ",\"min_mb\":" << static_cast<double>(mn) / kMB << ",\"max_mb\":" << static_cast<double>(mx) / kMB
           << ",\"flags\":\"" << HexU32(fl) << "\"}";
    }

    // Job membership.
    {
        using FnInJob = BOOL(WINAPI*)(HANDLE, HANDLE, PBOOL);
        auto fn = reinterpret_cast<FnInJob>(KbProc("IsProcessInJob"));
        BOOL in_job = FALSE;
        BOOL ok = fn ? fn(GetCurrentProcess(), nullptr, &in_job) : FALSE;
        os << ",\"in_job\":{\"ok\":" << (ok ? "true" : "false") << ",\"value\":" << (in_job ? "true" : "false") << "}";
    }

    // Presence-only check for partition APIs (never invoked).
    os << ",\"exports_present\":{"
       << "\"OpenDedicatedMemoryPartition\":" << (KbProc("OpenDedicatedMemoryPartition") ? "true" : "false")
       << ",\"NtCreatePartition\":" << (NtProc("NtCreatePartition") ? "true" : "false")
       << ",\"NtManagePartition\":" << (NtProc("NtManagePartition") ? "true" : "false")
       << ",\"CreateIoRing\":" << (KbProc("CreateIoRing") ? "true" : "false")
       << ",\"SetProcessWorkingSetSizeEx\":" << (KbProc("SetProcessWorkingSetSizeEx") ? "true" : "false")
       << "}";

    // SystemProcessInformation (class 5): which processes share the VM and how much they hold.
    {
        using FnNtQsi = LONG(NTAPI*)(ULONG, PVOID, ULONG, PULONG);
        auto fn = reinterpret_cast<FnNtQsi>(NtProc("NtQuerySystemInformation"));
        std::vector<uint8_t> buf(4 * kMB);
        ULONG ret = 0;
        LONG st = fn ? fn(5, buf.data(), static_cast<ULONG>(buf.size()), &ret) : -1;
        os << ",\"process_list\":{\"ntstatus\":\"" << HexU32(static_cast<uint32_t>(st)) << "\",\"items\":[";
        if (st == 0) {
            size_t off = 0;
            bool first = true;
            int guard = 0;
            double sum_private = 0, sum_ws = 0;
            while (off + 208 <= buf.size() && guard++ < 1024) {
                const uint8_t* e = buf.data() + off;
                ULONG next = *reinterpret_cast<const ULONG*>(e + 0);
                USHORT name_len = *reinterpret_cast<const USHORT*>(e + 56);
                const wchar_t* name_ptr = *reinterpret_cast<wchar_t* const*>(e + 64);
                uintptr_t pid = *reinterpret_cast<const uintptr_t*>(e + 80);
                SIZE_T ws = *reinterpret_cast<const SIZE_T*>(e + 144);
                SIZE_T priv = *reinterpret_cast<const SIZE_T*>(e + 200);
                std::wstring nm = (name_ptr && name_len) ? std::wstring(name_ptr, name_len / 2) : L"<idle>";
                sum_private += static_cast<double>(priv) / kMB;
                sum_ws += static_cast<double>(ws) / kMB;
                if (!first) os << ",";
                first = false;
                os << "{\"pid\":" << pid << ",\"name\":\"" << JsonEscape(WideToUtf8(nm))
                   << "\",\"ws_mb\":" << static_cast<double>(ws) / kMB
                   << ",\"private_mb\":" << static_cast<double>(priv) / kMB << "}";
                if (next == 0) break;
                off += next;
            }
            os << "],\"sum_private_mb\":" << sum_private << ",\"sum_ws_mb\":" << sum_ws << "}";
        } else {
            os << "]}";
        }
    }
    os << "}";
    return os.str();
}

// ---------------------------------------------------------------- test=commit
std::string TestCommit(const std::string& body) {
    int64_t private_cap_mb = JsonGetInt(body, "private_mb", 8192);
    int64_t section_cap_mb = JsonGetInt(body, "section_mb", 1024);
    int64_t file_total_mb = JsonGetInt(body, "file_mb", 2048);
    const size_t step = 64 * kMB;

    // Optional: allocate GPU DEFAULT-heap buffers first to measure the shared CPU/GPU pool.
    int64_t d3d_req_mb = JsonGetInt(body, "d3d_mb", 0);
    Microsoft::WRL::ComPtr<ID3D12Device> dev;
    std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>> gpu;
    HRESULT d3d_hr = S_OK;
    if (d3d_req_mb > 0) {
        d3d_hr = D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&dev));
        if (SUCCEEDED(d3d_hr)) {
            D3D12_HEAP_PROPERTIES hp{}; hp.Type = D3D12_HEAP_TYPE_DEFAULT;
            D3D12_RESOURCE_DESC rd{};
            rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; rd.Width = step; rd.Height = 1;
            rd.DepthOrArraySize = 1; rd.MipLevels = 1; rd.SampleDesc.Count = 1; rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            while (static_cast<int64_t>(gpu.size() * 64) < d3d_req_mb) {
                Microsoft::WRL::ComPtr<ID3D12Resource> r;
                d3d_hr = dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&r));
                if (FAILED(d3d_hr)) break;
                gpu.push_back(r);
            }
        }
    }
    double usage_after_gpu = UsageMb();
    size_t gpu_mb = gpu.size() * 64;
    std::string perf_after_gpu = PerfInfoJson();
    std::vector<void*> priv;
    priv.reserve(256);
    DWORD priv_err = 0;
    double t0 = QpcNowUs();
    while (static_cast<int64_t>(priv.size() * 64) < private_cap_mb) {
        void* p = VirtualAllocFromApp(nullptr, step, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (!p) { priv_err = GetLastError(); break; }
        for (size_t o = 0; o < step; o += 4096) static_cast<volatile uint8_t*>(p)[o] = 1;
        priv.push_back(p);
    }
    double priv_ms = (QpcNowUs() - t0) / 1000.0;
    std::string perf_at_ceiling = PerfInfoJson();
    std::string proc_at_ceiling = ProcMemJson();
    double usage_at_ceiling = UsageMb();

    // (a) pagefile-backed committed sections while private commit is exhausted.
    std::vector<std::pair<HANDLE, void*>> secs;
    DWORD sec_err = 0;
    int sec_stage = 0;  // 1=create failed, 2=map failed, 3=touch fault
    while (static_cast<int64_t>(secs.size() * 64) < section_cap_mb) {
        HANDLE h = CreateFileMappingFromApp(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE | SEC_COMMIT, step, nullptr);
        if (!h) { sec_err = GetLastError(); sec_stage = 1; break; }
        void* v = MapViewOfFileFromApp(h, FILE_MAP_READ | FILE_MAP_WRITE, 0, step);
        if (!v) { sec_err = GetLastError(); sec_stage = 2; CloseHandle(h); break; }
        struct T { uint8_t* p; size_t n; } tc{ static_cast<uint8_t*>(v), step };
        uint32_t exc = 0;
        if (!RunSehed([](void* c) { auto* t = static_cast<T*>(c); for (size_t o = 0; o < t->n; o += 4096) t->p[o] = 2; }, &tc, &exc)) {
            sec_err = exc; sec_stage = 3; UnmapViewOfFile(v); CloseHandle(h); break;
        }
        secs.push_back({ h, v });
    }
    double usage_after_sections = UsageMb();
    for (auto& s : secs) { UnmapViewOfFile(s.second); CloseHandle(s.first); }

    // (b) dirty file-backed rolling views in TempState while private commit is exhausted.
    std::wstring path = Utf8ToWide(UwpGetPaths().temp_folder + "\\memx_commit.bin");
    HANDLE hf = CreateFile2FromAppW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, CREATE_ALWAYS, nullptr);
    DWORD file_err = 0;
    int64_t file_written_mb = 0;
    double file_ms = 0, usage_peak_file = 0;
    bool verify_ok = false;
    if (hf == INVALID_HANDLE_VALUE) {
        file_err = GetLastError();
    } else {
        LARGE_INTEGER sz; sz.QuadPart = file_total_mb * static_cast<int64_t>(kMB);
        if (!SetFilePointerEx(hf, sz, nullptr, FILE_BEGIN) || !SetEndOfFile(hf)) {
            file_err = GetLastError();
        } else {
            HANDLE hm = CreateFileMappingFromApp(hf, nullptr, PAGE_READWRITE, 0, nullptr);
            if (!hm) {
                file_err = GetLastError();
            } else {
                const size_t win = 128 * kMB;
                double f0 = QpcNowUs();
                for (int64_t off = 0; off < file_total_mb * static_cast<int64_t>(kMB); off += win) {
                    void* v = MapViewOfFileFromApp(hm, FILE_MAP_READ | FILE_MAP_WRITE, off, win);
                    if (!v) { file_err = GetLastError(); break; }
                    struct T { uint64_t* p; size_t n; uint64_t base; } tc{ static_cast<uint64_t*>(v), win / 8, static_cast<uint64_t>(off) };
                    uint32_t exc = 0;
                    bool ok = RunSehed([](void* c) {
                        auto* t = static_cast<T*>(c);
                        for (size_t i = 0; i < t->n; i += 64) t->p[i] = t->base + i;
                    }, &tc, &exc);
                    usage_peak_file = (std::max)(usage_peak_file, UsageMb());
                    UnmapViewOfFile(v);
                    if (!ok) { file_err = exc; break; }
                    file_written_mb += static_cast<int64_t>(win / kMB);
                }
                file_ms = (QpcNowUs() - f0) / 1000.0;
                // Verify first window survived eviction.
                void* v = MapViewOfFileFromApp(hm, FILE_MAP_READ, 0, 4096);
                if (v) {
                    verify_ok = static_cast<uint64_t*>(v)[64] == 64;
                    UnmapViewOfFile(v);
                }
                CloseHandle(hm);
            }
        }
        CloseHandle(hf);
        DeleteFileFromAppW(path.c_str());
    }

    for (void* p : priv) VirtualFree(p, 0, MEM_RELEASE);
    gpu.clear();
    dev.Reset();

    std::ostringstream os;
    os << "{\"ok\":true,\"test\":\"commit\""
       << ",\"gpu\":{\"requested_mb\":" << d3d_req_mb << ",\"allocated_mb\":" << gpu_mb
       << ",\"hr\":\"" << HexU32(static_cast<uint32_t>(d3d_hr)) << "\",\"app_usage_mb\":" << usage_after_gpu
       << ",\"perf\":" << perf_after_gpu << "}"
       << ",\"private\":{\"committed_mb\":" << priv.size() * 64 << ",\"stop_err\":" << priv_err
       << ",\"ms\":" << priv_ms << ",\"app_usage_mb\":" << usage_at_ceiling
       << ",\"perf\":" << perf_at_ceiling << ",\"process_mem\":" << proc_at_ceiling << "}"
       << ",\"pagefile_section_at_ceiling\":{\"mapped_touched_mb\":" << secs.size() * 64
       << ",\"stop_err\":" << sec_err << ",\"stop_stage\":" << sec_stage
       << ",\"app_usage_mb\":" << usage_after_sections << "}"
       << ",\"dirty_file_views_at_ceiling\":{\"requested_mb\":" << file_total_mb
       << ",\"written_mb\":" << file_written_mb << ",\"err\":" << file_err
       << ",\"ms\":" << file_ms
       << ",\"write_mbs\":" << (file_ms > 0 ? file_written_mb / (file_ms / 1000.0) : 0)
       << ",\"peak_app_usage_mb\":" << usage_peak_file
       << ",\"readback_ok\":" << (verify_ok ? "true" : "false") << "}}";
    return os.str();
}

// ---------------------------------------------------------------- test=alias
std::string TestAlias(const std::string& body) {
    int64_t unique_mb = (std::max<int64_t>)(1, JsonGetInt(body, "unique_mb", 64));
    int64_t virtual_mb = (std::max<int64_t>)(64, JsonGetInt(body, "virtual_mb", 4096));
    int64_t churn = JsonGetInt(body, "churn", 2000);
    size_t unique_bytes = static_cast<size_t>(unique_mb) * kMB;
    size_t unique_chunks = unique_bytes / kChunk;
    size_t slots = static_cast<size_t>(virtual_mb) * kMB / kChunk;

    std::ostringstream os;
    os << "{\"ok\":true,\"test\":\"alias\",\"unique_mb\":" << unique_mb << ",\"virtual_mb\":" << virtual_mb;
    double u0 = UsageMb();

    HANDLE hs = CreateFileMappingFromApp(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE | SEC_COMMIT, unique_bytes, nullptr);
    if (!hs) {
        os << ",\"section_err\":" << GetLastError() << "}";
        return os.str();
    }
    // Fill backing store through a temporary view; also time a dedup-style 64 KB hash scan.
    double scan_gbs = 0, zero_scan_gbs = 0;
    {
        uint8_t* w = static_cast<uint8_t*>(MapViewOfFileFromApp(hs, FILE_MAP_WRITE, 0, unique_bytes));
        if (w) {
            uint64_t s = 0x9E3779B97F4A7C15ull;
            for (size_t i = 0; i < unique_bytes / 8; ++i) reinterpret_cast<uint64_t*>(w)[i] = XorShift(s);
            for (size_t c = 0; c < unique_chunks; ++c) reinterpret_cast<uint64_t*>(w + c * kChunk)[0] = c;
            volatile uint64_t sink = 0;
            double h0 = QpcNowUs();
            for (size_t c = 0; c < unique_chunks; ++c) {
                const uint64_t* q = reinterpret_cast<const uint64_t*>(w + c * kChunk);
                uint64_t h = 0xcbf29ce484222325ull;
                for (size_t i = 0; i < kChunk / 8; ++i) h = (h ^ q[i]) * 0x100000001b3ull;
                sink += h;
            }
            double h1 = QpcNowUs();
            std::vector<uint8_t> zeros(kChunk, 0);
            for (size_t c = 0; c < unique_chunks; ++c) sink += (memcmp(w + c * kChunk, zeros.data(), kChunk) == 0);
            double h2 = QpcNowUs();
            scan_gbs = (unique_bytes / 1e9) / ((h1 - h0) / 1e6);
            zero_scan_gbs = (unique_bytes / 1e9) / ((h2 - h1) / 1e6);
            UnmapViewOfFile(w);
        }
    }

    uint8_t* base = static_cast<uint8_t*>(VirtualAlloc2FromApp(nullptr, nullptr, slots * kChunk,
        MEM_RESERVE | MEM_RESERVE_PLACEHOLDER, PAGE_NOACCESS, nullptr, 0));
    if (!base) {
        os << ",\"placeholder_err\":" << GetLastError() << "}";
        CloseHandle(hs);
        return os.str();
    }
    double s0 = QpcNowUs();
    size_t split_ok = 1;
    for (size_t i = 0; i + 1 < slots; ++i) {
        if (!VirtualFree(base + i * kChunk, kChunk, MEM_RELEASE | MEM_PRESERVE_PLACEHOLDER)) break;
        ++split_ok;
    }
    double split_us = (QpcNowUs() - s0) / (split_ok ? split_ok : 1);

    std::vector<uint8_t> mapped(slots, 0);
    size_t map_ok = 0;
    DWORD map_err = 0;
    double m0 = QpcNowUs();
    for (size_t i = 0; i < slots && i < split_ok; ++i) {
        uint64_t off = static_cast<uint64_t>(i % unique_chunks) * kChunk;
        void* v = MapViewOfFile3FromApp(hs, nullptr, base + i * kChunk, off, kChunk,
            MEM_REPLACE_PLACEHOLDER, PAGE_READONLY, nullptr, 0);
        if (!v) { map_err = GetLastError(); break; }
        mapped[i] = 1;
        ++map_ok;
    }
    double map_us = (QpcNowUs() - m0) / (map_ok ? map_ok : 1);
    double u_mapped = UsageMb();

    // Readback: slot i must show chunk (i % unique_chunks).
    size_t verify_bad = 0;
    for (size_t i = 0; i < map_ok; i += (map_ok / 64 + 1)) {
        if (reinterpret_cast<uint64_t*>(base + i * kChunk)[0] != i % unique_chunks) ++verify_bad;
    }
    // Touch-read every aliased slot (TLB / soft-fault cost of aliasing).
    volatile uint64_t sink = 0;
    double r0 = QpcNowUs();
    for (size_t i = 0; i < map_ok; ++i)
        for (size_t o = 0; o < kChunk; o += 4096) sink += base[i * kChunk + o];
    double touch_us_per_slot = (QpcNowUs() - r0) / (map_ok ? map_ok : 1);

    // Remap churn (copy-on-write / dedup retarget cost) with UnmapViewOfFile2(MEM_PRESERVE_PLACEHOLDER).
    using FnUnmap2 = BOOL(WINAPI*)(HANDLE, PVOID, ULONG);
    auto unmap2 = reinterpret_cast<FnUnmap2>(KbProc("UnmapViewOfFile2"));
    int64_t churn_ok = 0;
    DWORD churn_err = 0;
    double churn_us = 0;
    if (unmap2 && map_ok > 0) {
        double c0 = QpcNowUs();
        for (int64_t k = 0; k < churn; ++k) {
            size_t i = static_cast<size_t>(k) % map_ok;
            if (!unmap2(GetCurrentProcess(), base + i * kChunk, MEM_PRESERVE_PLACEHOLDER)) { churn_err = GetLastError(); break; }
            uint64_t off = static_cast<uint64_t>((i + 1) % unique_chunks) * kChunk;
            if (!MapViewOfFile3FromApp(hs, nullptr, base + i * kChunk, off, kChunk, MEM_REPLACE_PLACEHOLDER, PAGE_READONLY, nullptr, 0)) {
                churn_err = GetLastError(); mapped[i] = 0; break;
            }
            ++churn_ok;
        }
        churn_us = (QpcNowUs() - c0) / (churn_ok ? churn_ok : 1);
    }

    for (size_t i = 0; i < split_ok; ++i) {
        if (mapped[i]) UnmapViewOfFile(base + i * kChunk);
        else VirtualFree(base + i * kChunk, 0, MEM_RELEASE);
    }
    CloseHandle(hs);

    os << ",\"hash_scan_gbs\":" << scan_gbs << ",\"zero_scan_gbs\":" << zero_scan_gbs
       << ",\"slots\":" << slots << ",\"split_ok\":" << split_ok << ",\"split_us\":" << split_us
       << ",\"mapped_slots\":" << map_ok << ",\"mapped_mb\":" << static_cast<double>(map_ok) * kChunk / kMB
       << ",\"map_err\":" << map_err << ",\"map_us\":" << map_us
       << ",\"verify_bad\":" << verify_bad << ",\"touch_us_per_slot\":" << touch_us_per_slot
       << ",\"app_usage_before_mb\":" << u0 << ",\"app_usage_mapped_mb\":" << u_mapped
       << ",\"unmap2_available\":" << (unmap2 ? "true" : "false")
       << ",\"churn_ok\":" << churn_ok << ",\"churn_err\":" << churn_err << ",\"churn_us\":" << churn_us
       << ",\"perf\":" << PerfInfoJson() << "}";
    return os.str();
}

// ---------------------------------------------------------------- test=quota
std::string TestQuota(const std::string& body) {
    int64_t view_mb = (std::max<int64_t>)(1, JsonGetInt(body, "view_mb", 64));
    std::string backing = JsonGetString(body, "backing", "reserve");  // reserve|commit|file
    size_t vsz = static_cast<size_t>(view_mb) * kMB;
    // commit: small committed section mapped repeatedly (isolates view quota from commit).
    const uint64_t sec_sz = backing == "commit" ? 256ull * kMB : 4096ull * kMB;
    std::ostringstream os;
    os << "{\"ok\":true,\"test\":\"quota\",\"backing\":\"" << JsonEscape(backing) << "\",\"view_mb\":" << view_mb;

    std::vector<std::wstring> files;
    auto make = [&](int k) -> HANDLE {
        if (backing == "file") {
            std::wstring p = Utf8ToWide(UwpGetPaths().temp_folder + "\\memx_quota" + std::to_string(k) + ".bin");
            HANDLE f = CreateFile2FromAppW(p.c_str(), GENERIC_READ | GENERIC_WRITE, 0, CREATE_ALWAYS, nullptr);
            if (f == INVALID_HANDLE_VALUE) return nullptr;
            files.push_back(p);
            LARGE_INTEGER li; li.QuadPart = static_cast<LONGLONG>(sec_sz);
            SetFilePointerEx(f, li, nullptr, FILE_BEGIN);
            SetEndOfFile(f);
            HANDLE m = CreateFileMappingFromApp(f, nullptr, PAGE_READWRITE, 0, nullptr);
            CloseHandle(f);
            return m;
        }
        ULONG prot = PAGE_READWRITE | (backing == "commit" ? SEC_COMMIT : SEC_RESERVE);
        return CreateFileMappingFromApp(INVALID_HANDLE_VALUE, nullptr, prot, sec_sz, nullptr);
    };
    HANDLE a = make(0);
    HANDLE b = make(1);
    if (!a || !b) {
        os << ",\"section_err\":" << GetLastError() << "}";
        if (a) CloseHandle(a);
        if (b) CloseHandle(b);
        for (auto& f : files) DeleteFileFromAppW(f.c_str());
        return os.str();
    }
    auto fill = [&](HANDLE h, std::vector<void*>& out, DWORD& err, size_t cap) {
        for (size_t i = 0; i < cap; ++i) {
            void* v = MapViewOfFileFromApp(h, FILE_MAP_READ | FILE_MAP_WRITE, (i * vsz) % sec_sz, vsz);
            if (!v) { err = GetLastError(); return; }
            out.push_back(v);
        }
    };
    std::vector<void*> va, vb, vro, vsame;
    DWORD ea = 0, eb = 0, ero = 0, esame = 0;
    size_t cap = static_cast<size_t>(8192 / view_mb);
    fill(a, va, ea, cap);
    fill(b, vb, eb, 4);  // per-section or per-process?

    // Same section, read-only access: does protection change accounting?
    for (size_t i = 0; i < 4; ++i) {
        void* v = MapViewOfFileFromApp(a, FILE_MAP_READ, 0, vsz);
        if (!v) { ero = GetLastError(); break; }
        vro.push_back(v);
    }
    // Refund: unmap 2 views of A, then try B again.
    size_t freed = 0;
    while (!va.empty() && freed < 2) { UnmapViewOfFile(va.back()); va.pop_back(); ++freed; }
    fill(b, vsame, esame, 4);

    // Placeholder-based views (MapViewOfFile3FromApp) - same quota?
    std::vector<void*> vph;
    DWORD eph = 0;
    for (size_t i = 0; i < 4; ++i) {
        void* v = MapViewOfFile3FromApp(b, nullptr, nullptr, 0, vsz, 0, PAGE_READWRITE, nullptr, 0);
        if (!v) { eph = GetLastError(); break; }
        vph.push_back(v);
    }

    os << ",\"section_a_views\":" << va.size() + freed << ",\"section_a_mb\":" << (va.size() + freed) * view_mb
       << ",\"section_a_err\":" << ea
       << ",\"section_b_after_a_full\":" << vb.size() << ",\"section_b_err\":" << eb
       << ",\"readonly_views_after_full\":" << vro.size() << ",\"readonly_err\":" << ero
       << ",\"unmapped_from_a\":" << freed
       << ",\"section_b_after_refund\":" << vsame.size() << ",\"refund_err\":" << esame
       << ",\"mapviewoffile3_after\":" << vph.size() << ",\"mapviewoffile3_err\":" << eph
       << ",\"app_usage_mb\":" << UsageMb();

    for (void* v : va) UnmapViewOfFile(v);
    for (void* v : vb) UnmapViewOfFile(v);
    for (void* v : vro) UnmapViewOfFile(v);
    for (void* v : vsame) UnmapViewOfFile(v);
    for (void* v : vph) UnmapViewOfFile(v);
    CloseHandle(a);
    CloseHandle(b);
    for (auto& f : files) DeleteFileFromAppW(f.c_str());
    os << "}";
    return os.str();
}

// ---------------------------------------------------------------- test=compress
using FnWs = LONG(NTAPI*)(USHORT, PULONG, PULONG);
using FnComp = LONG(NTAPI*)(USHORT, PUCHAR, ULONG, PUCHAR, ULONG, ULONG, PULONG, PVOID);
using FnDecomp = LONG(NTAPI*)(USHORT, PUCHAR, ULONG, PUCHAR, ULONG, PULONG, PVOID);

struct CopyCtx { uint8_t* dst; const uint8_t* src; size_t n; };

void FillDataset(const std::string& kind, std::vector<uint8_t>& buf) {
    uint64_t s = 0x1234567887654321ull;
    size_t n = buf.size();
    if (kind == "zero") {
        std::fill(buf.begin(), buf.end(), 0);
    } else if (kind == "sparse") {  // 85% zero 4 KB pages, rest random (typical guest heap)
        std::fill(buf.begin(), buf.end(), 0);
        for (size_t p = 0; p < n; p += 4096)
            if (XorShift(s) % 100 < 15)
                for (size_t i = p; i < p + 4096 && i < n; i += 8) *reinterpret_cast<uint64_t*>(&buf[i]) = XorShift(s);
    } else if (kind == "text") {
        static const char* words[] = { "player", "enemy", "_texture", "level", "0x0000", "shader", "anim",
                                       "struct", "  ", "\n", "sound", "the", "data", "{", "}", "=", "1.0f" };
        size_t i = 0;
        while (i < n) {
            const char* w = words[XorShift(s) % (sizeof(words) / sizeof(words[0]))];
            for (const char* c = w; *c && i < n; ++c) buf[i++] = static_cast<uint8_t>(*c);
        }
    } else if (kind == "vertex") {  // float3 pos + float3 normal + float2 uv, random-walk mesh
        float x = 0, y = 0, z = 0;
        size_t i = 0;
        while (i + 32 <= n) {
            x += (XorShift(s) % 200 - 100) * 0.001f; y += (XorShift(s) % 200 - 100) * 0.001f; z += 0.01f;
            float v[8] = { x, y, z, 0.0f, 1.0f, 0.0f, x * 0.5f, z * 0.25f };
            memcpy(&buf[i], v, 32);
            i += 32;
        }
    } else if (kind == "code") {  // real x64 code/data from loaded system DLLs
        const wchar_t* mods[] = { L"ntdll.dll", L"kernelbase.dll", L"d3d12.dll", L"dxgi.dll", L"ucrtbase.dll" };
        size_t i = 0;
        for (const wchar_t* m : mods) {
            HMODULE h = GetModuleHandleW(m);
            if (!h || i >= n) continue;
            auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(h);
            auto* nth = reinterpret_cast<const IMAGE_NT_HEADERS*>(reinterpret_cast<const uint8_t*>(h) + dos->e_lfanew);
            size_t take = (std::min)(static_cast<size_t>(nth->OptionalHeader.SizeOfImage), n - i);
            // Copy page by page so a no-access page only drops that page.
            for (size_t o = 0; o < take; o += 4096) {
                CopyCtx c{ &buf[i + o], reinterpret_cast<const uint8_t*>(h) + o, (std::min)(size_t(4096), take - o) };
                uint32_t exc = 0;
                RunSehed([](void* p) { auto* cc = static_cast<CopyCtx*>(p); memcpy(cc->dst, cc->src, cc->n); }, &c, &exc);
            }
            i += take;
        }
        for (size_t k = 0; i < n; ++i, ++k) buf[i] = buf[k];
    } else if (kind == "mixed") {  // quarter each: sparse heap, text, vertex, code
        size_t q = (n / 4) & ~size_t(kChunk - 1);
        const char* parts[] = { "sparse", "text", "vertex", "code" };
        for (int k = 0; k < 4; ++k) {
            size_t len = (k == 3) ? n - 3 * q : q;
            std::vector<uint8_t> tmp(len);
            FillDataset(parts[k], tmp);
            memcpy(&buf[k * q], tmp.data(), len);
        }
    } else {  // random
        for (size_t i = 0; i + 8 <= n; i += 8) *reinterpret_cast<uint64_t*>(&buf[i]) = XorShift(s);
    }
}

std::string TestCompress(const std::string& body) {
    int64_t mb = (std::max<int64_t>)(1, (std::min<int64_t>)(256, JsonGetInt(body, "mb", 32)));
    auto ws_fn = reinterpret_cast<FnWs>(NtProc("RtlGetCompressionWorkSpaceSize"));
    auto c_fn = reinterpret_cast<FnComp>(NtProc("RtlCompressBuffer"));
    auto d_fn = reinterpret_cast<FnDecomp>(NtProc("RtlDecompressBufferEx"));
    std::ostringstream os;
    os << "{\"ok\":true,\"test\":\"compress\",\"mb\":" << mb
       << ",\"rtl_available\":" << ((ws_fn && c_fn && d_fn) ? "true" : "false");
    if (!(ws_fn && c_fn && d_fn)) { os << "}"; return os.str(); }

    struct Fmt { const char* name; USHORT id; };
    const Fmt fmts[] = { { "lznt1", 2 }, { "xpress", 3 }, { "xpress_huff", 4 } };
    const char* kinds[] = { "zero", "sparse", "text", "vertex", "code", "random" };
    size_t n = static_cast<size_t>(mb) * kMB;
    std::vector<uint8_t> src(n), dst(kChunk + 4096), back(kChunk);

    os << ",\"results\":[";
    bool first = true;
    for (const char* kind : kinds) {
        FillDataset(kind, src);
        for (const Fmt& f : fmts) {
            ULONG ws_sz = 0, frag = 0;
            LONG st = ws_fn(f.id, &ws_sz, &frag);
            std::vector<uint8_t> ws(ws_sz ? ws_sz : 1);
            uint64_t comp_total = 0;
            bool all_ok = st == 0, verify = true;
            double tc = 0, td = 0;
            for (size_t off = 0; off < n && all_ok; off += kChunk) {
                ULONG out = 0;
                double a = QpcNowUs();
                st = c_fn(f.id, &src[off], kChunk, dst.data(), static_cast<ULONG>(dst.size()), 4096, &out, ws.data());
                double b = QpcNowUs();
                tc += b - a;
                if (st == 0x117 /* STATUS_BUFFER_ALL_ZEROS */) { comp_total += 0; continue; }
                if (st != 0) { all_ok = false; break; }
                comp_total += out;
                ULONG got = 0;
                a = QpcNowUs();
                st = d_fn(f.id, back.data(), kChunk, dst.data(), out, &got, ws.data());
                td += QpcNowUs() - a;
                if (st != 0 || got != kChunk || memcmp(back.data(), &src[off], kChunk) != 0) verify = false;
            }
            if (!first) os << ",";
            first = false;
            os << "{\"data\":\"" << kind << "\",\"fmt\":\"" << f.name << "\",\"ok\":" << (all_ok ? "true" : "false")
               << ",\"status\":\"" << HexU32(static_cast<uint32_t>(st)) << "\""
               << ",\"ratio\":" << (comp_total ? static_cast<double>(n) / comp_total : 0.0)
               << ",\"comp_mbs\":" << (tc > 0 ? mb / (tc / 1e6) : 0)
               << ",\"decomp_mbs\":" << (td > 0 ? mb / (td / 1e6) : 0)
               << ",\"verify\":" << (verify ? "true" : "false") << "}";
        }
    }
    os << "]}";
    return os.str();
}

// ---------------------------------------------------------------- test=io
struct IoRingCapsMini { int MaxVersion; UINT32 MaxSubmissionQueueSize; UINT32 MaxCompletionQueueSize; int FeatureFlags; };

std::string TestIo(const std::string& body) {
    int64_t mb = (std::max<int64_t>)(256, JsonGetInt(body, "mb", 1024));
    int64_t reads = (std::max<int64_t>)(256, JsonGetInt(body, "reads", 4096));
    std::ostringstream os;
    os << "{\"ok\":true,\"test\":\"io\",\"file_mb\":" << mb;

    {
        using FnCaps = HRESULT(WINAPI*)(IoRingCapsMini*);
        auto fn = reinterpret_cast<FnCaps>(KbProc("QueryIoRingCapabilities"));
        IoRingCapsMini caps{};
        HRESULT hr = fn ? fn(&caps) : E_NOTIMPL;
        os << ",\"ioring\":{\"query_available\":" << (fn ? "true" : "false")
           << ",\"create_available\":" << (KbProc("CreateIoRing") ? "true" : "false")
           << ",\"hr\":\"" << HexU32(static_cast<uint32_t>(hr)) << "\",\"max_version\":" << caps.MaxVersion
           << ",\"max_sq\":" << caps.MaxSubmissionQueueSize << ",\"max_cq\":" << caps.MaxCompletionQueueSize
           << ",\"features\":\"" << HexU32(static_cast<uint32_t>(caps.FeatureFlags)) << "\"}";
    }

    std::wstring path = Utf8ToWide(UwpGetPaths().temp_folder + "\\memx_io.bin");
    CREATEFILE2_EXTENDED_PARAMETERS ep{};
    ep.dwSize = sizeof(ep);
    ep.dwFileAttributes = FILE_ATTRIBUTE_NORMAL;
    ep.dwFileFlags = FILE_FLAG_NO_BUFFERING | FILE_FLAG_OVERLAPPED | FILE_FLAG_DELETE_ON_CLOSE;
    HANDLE hf = CreateFile2FromAppW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, CREATE_ALWAYS, &ep);
    if (hf == INVALID_HANDLE_VALUE) {
        os << ",\"open_err\":" << GetLastError() << "}";
        return os.str();
    }

    const size_t blk = kMB;
    constexpr int kMaxQd = 32;
    uint8_t* pool = static_cast<uint8_t*>(VirtualAllocFromApp(nullptr, kMaxQd * blk, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    HANDLE ev[kMaxQd];
    for (int i = 0; i < kMaxQd; ++i) ev[i] = CreateEventExW(nullptr, nullptr, CREATE_EVENT_MANUAL_RESET, EVENT_ALL_ACCESS);
    uint64_t seed = 0xABCDEF;
    for (size_t i = 0; i < kMaxQd * blk / 8; ++i) reinterpret_cast<uint64_t*>(pool)[i] = XorShift(seed);

    // Runs `count` async ops of `size` bytes at queue depth `qd`; offsets random-aligned or sequential.
    auto run = [&](bool write, int qd, size_t size, int64_t count, bool random, DWORD& err) -> double {
        OVERLAPPED ov[kMaxQd]{};
        bool busy[kMaxQd]{};
        uint64_t slots = static_cast<uint64_t>(mb) * kMB / size;
        uint64_t seq = 0, rs = 0x5555 + qd;
        int64_t issued = 0, done = 0;
        err = 0;
        double t0 = QpcNowUs();
        auto issue = [&](int i) -> bool {
            uint64_t off = (random ? (XorShift(rs) % slots) : (seq++ % slots)) * size;
            ov[i] = OVERLAPPED{};
            ov[i].Offset = static_cast<DWORD>(off);
            ov[i].OffsetHigh = static_cast<DWORD>(off >> 32);
            ov[i].hEvent = ev[i];
            ResetEvent(ev[i]);
            BOOL ok = write ? WriteFile(hf, pool + i * blk, static_cast<DWORD>(size), nullptr, &ov[i])
                            : ReadFile(hf, pool + i * blk, static_cast<DWORD>(size), nullptr, &ov[i]);
            if (!ok && GetLastError() != ERROR_IO_PENDING) { err = GetLastError(); return false; }
            busy[i] = true;
            ++issued;
            return true;
        };
        for (int i = 0; i < qd && issued < count; ++i) if (!issue(i)) return 0;
        while (done < count) {
            DWORD w = WaitForMultipleObjectsEx(qd, ev, FALSE, 10000, FALSE);
            if (w >= WAIT_OBJECT_0 + static_cast<DWORD>(qd)) { err = w == WAIT_TIMEOUT ? WAIT_TIMEOUT : GetLastError(); break; }
            int i = static_cast<int>(w - WAIT_OBJECT_0);
            DWORD got = 0;
            if (!GetOverlappedResult(hf, &ov[i], &got, FALSE)) { err = GetLastError(); break; }
            busy[i] = false;
            ++done;
            if (issued < count) { if (!issue(i)) break; } else ResetEvent(ev[i]);
        }
        for (int i = 0; i < qd; ++i) if (busy[i]) { DWORD g; GetOverlappedResult(hf, &ov[i], &g, TRUE); }
        double sec = (QpcNowUs() - t0) / 1e6;
        return sec > 0 ? (static_cast<double>(done) * size / kMB) / sec : 0;
    };

    LARGE_INTEGER sz; sz.QuadPart = mb * static_cast<int64_t>(kMB);
    SetFilePointerEx(hf, sz, nullptr, FILE_BEGIN);
    SetEndOfFile(hf);
    DWORD werr = 0;
    double write_mbs = run(true, 8, kMB, mb, false, werr);
    os << ",\"seq_write_1m_qd8_mbs\":" << write_mbs << ",\"write_err\":" << werr << ",\"reads\":[";

    struct Case { int qd; size_t size; bool random; };
    const Case cases[] = {
        { 1, kChunk, true }, { 4, kChunk, true }, { 8, kChunk, true }, { 16, kChunk, true }, { 32, kChunk, true },
        { 1, kMB, false }, { 8, kMB, false }, { 32, kMB, false }, { 32, 256 * 1024, true },
    };
    bool first = true;
    for (const Case& c : cases) {
        DWORD e = 0;
        int64_t cnt = c.size >= kMB ? (std::min<int64_t>)(mb, reads / 4) : reads;
        double mbs = run(false, c.qd, c.size, cnt, c.random, e);
        if (!first) os << ",";
        first = false;
        os << "{\"qd\":" << c.qd << ",\"kb\":" << c.size / 1024 << ",\"random\":" << (c.random ? "true" : "false")
           << ",\"ops\":" << cnt << ",\"mbs\":" << mbs
           << ",\"iops\":" << (mbs * kMB / c.size) << ",\"err\":" << e << "}";
    }
    os << "],\"app_usage_mb\":" << UsageMb() << "}";

    for (int i = 0; i < kMaxQd; ++i) CloseHandle(ev[i]);
    VirtualFree(pool, 0, MEM_RELEASE);
    CloseHandle(hf);
    return os.str();
}

} // namespace

void FillBenchDataset(const std::string& kind, std::vector<uint8_t>& buf) { FillDataset(kind, buf); }

std::string HandleMemoryX(const std::string& body) {
    std::string test = JsonGetString(body, "test", "vm");
    LogInfo("memx", "test=" + test);
    if (test == "vm") return TestVm();
    if (test == "commit") return TestCommit(body);
    if (test == "alias") return TestAlias(body);
    if (test == "quota") return TestQuota(body);
    if (test == "compress") return TestCompress(body);
    if (test == "io") return TestIo(body);
    return "{\"ok\":false,\"error\":\"unknown test (vm|commit|alias|quota|compress|io)\"}";
}

} // namespace xbprobe
