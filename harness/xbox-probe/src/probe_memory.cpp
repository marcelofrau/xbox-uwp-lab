#include "probe_common.hpp"
#include "uwp_bridge.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <fileapifromapp.h>
#include <memoryapi.h>
#include <processthreadsapi.h>
#include <jobapi.h>
#include <jobapi2.h>
#include <wrl/client.h>

#include <cstring>
#include <sstream>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;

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
    auto extended = UwpGetExtendedMemoryStats();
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
       << ",\"expected_limit_mb\":" << ToMb(uwp.expected_limit_bytes)
       << ",\"has_expanded_resources\":" << (uwp.has_expanded_resources ? "true" : "false")
       << ",\"has_expanded_resources_hr\":\"" << HexU32(static_cast<uint32_t>(uwp.has_expanded_resources_hr)) << "\""
       << ",\"level\":" << uwp.usage_level << "}"
       << ",\"extended_memory\":{\"available\":" << (extended.available ? "true" : "false")
       << ",\"activation_hr\":\"" << HexU32(static_cast<uint32_t>(extended.activation_hr)) << "\""
       << ",\"query_hr\":\"" << HexU32(static_cast<uint32_t>(extended.query_hr)) << "\""
       << ",\"get_hr\":\"" << HexU32(static_cast<uint32_t>(extended.get_hr)) << "\""
       << ",\"app_usage_mb\":" << ToMb(extended.app_usage_bytes)
       << ",\"app_limit_mb\":" << ToMb(extended.app_limit_bytes)
       << ",\"extended_usage_mb\":" << ToMb(extended.extended_usage_bytes)
       << ",\"extended_limit_mb\":" << ToMb(extended.extended_limit_bytes) << "}"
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

std::string HandleMemoryRecovery(const std::string& body) {
    int64_t step_mb = JsonGetInt(body, "step_mb", 256);
    int64_t max_mb = JsonGetInt(body, "max_mb", 6144);
    int64_t release_mb = JsonGetInt(body, "release_mb", 512);
    if (step_mb < 1) step_mb = 1;
    if (step_mb > 512) step_mb = 512;
    if (max_mb < step_mb) max_mb = step_mb;
    if (max_mb > 32768) max_mb = 32768;
    if (release_mb < step_mb) release_mb = step_mb;

    const size_t step_bytes = static_cast<size_t>(step_mb) * 1024ULL * 1024ULL;
    std::vector<void*> allocations;
    uint64_t held_bytes = 0;
    DWORD failure_error = 0;
    double failure_at_us = 0.0;
    auto baseline = UwpGetMemoryStats();
    const double start_us = QpcNowUs();

    for (int64_t requested = 0; requested < max_mb; requested += step_mb) {
        void* p = VirtualAllocFromApp(nullptr, step_bytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (!p) {
            failure_error = GetLastError();
            failure_at_us = QpcNowUs();
            break;
        }
        TouchRegion(p, step_bytes, 4096);
        allocations.push_back(p);
        held_bytes += step_bytes;
    }

    auto at_failure = UwpGetMemoryStats();
    const uint64_t release_bytes_target = static_cast<uint64_t>(release_mb) * 1024ULL * 1024ULL;
    uint64_t released_bytes = 0;
    DWORD release_error = 0;
    while (!allocations.empty() && released_bytes < release_bytes_target) {
        void* p = allocations.back();
        if (!VirtualFree(p, 0, MEM_RELEASE)) {
            release_error = GetLastError();
            break;
        }
        allocations.pop_back();
        held_bytes -= step_bytes;
        released_bytes += step_bytes;
    }

    auto after_release = UwpGetMemoryStats();
    const double retry_start_us = QpcNowUs();
    void* retry = VirtualAllocFromApp(nullptr, static_cast<size_t>(release_bytes_target),
                                     MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    const double retry_end_us = QpcNowUs();
    DWORD retry_error = retry ? 0 : GetLastError();
    bool retry_touched = false;
    uint32_t touch_exception = 0;
    if (retry) {
        TouchCtx tc{retry, static_cast<size_t>(release_bytes_target), 4096};
        retry_touched = RunSehed(TouchSehedThunk, &tc, &touch_exception);
    }
    auto after_retry = UwpGetMemoryStats();
    if (retry) VirtualFree(retry, 0, MEM_RELEASE);
    for (auto it = allocations.rbegin(); it != allocations.rend(); ++it) {
        VirtualFree(*it, 0, MEM_RELEASE);
    }
    auto final = UwpGetMemoryStats();

    std::ostringstream os;
    os << "{\"ok\":true"
       << ",\"step_bytes\":" << static_cast<uint64_t>(step_bytes)
       << ",\"release_target_bytes\":" << release_bytes_target
       << ",\"held_at_failure_bytes\":" << (held_bytes + released_bytes)
       << ",\"failure_error\":" << failure_error
       << ",\"failure_hr\":\"" << HexU32(failure_error == 0 ? 0 : HRESULT_FROM_WIN32(failure_error)) << "\""
       << ",\"failure_elapsed_ms\":" << ((failure_at_us > 0 ? failure_at_us : QpcNowUs()) - start_us) / 1000.0
       << ",\"released_bytes\":" << released_bytes
       << ",\"release_error\":" << release_error
       << ",\"retry_requested_bytes\":" << release_bytes_target
       << ",\"retry_ok\":" << (retry ? "true" : "false")
       << ",\"retry_error\":" << retry_error
       << ",\"retry_hr\":\"" << HexU32(retry_error == 0 ? 0 : HRESULT_FROM_WIN32(retry_error)) << "\""
       << ",\"retry_touched\":" << (retry_touched ? "true" : "false")
       << ",\"touch_exception\":\"" << HexU32(touch_exception) << "\""
       << ",\"retry_elapsed_ms\":" << (retry_end_us - retry_start_us) / 1000.0
       << ",\"baseline\":{\"usage_bytes\":" << baseline.usage_bytes << ",\"limit_bytes\":" << baseline.limit_bytes << ",\"level\":" << baseline.usage_level << "}"
       << ",\"at_failure\":{\"usage_bytes\":" << at_failure.usage_bytes << ",\"limit_bytes\":" << at_failure.limit_bytes << ",\"level\":" << at_failure.usage_level << "}"
       << ",\"after_release\":{\"usage_bytes\":" << after_release.usage_bytes << ",\"limit_bytes\":" << after_release.limit_bytes << ",\"level\":" << after_release.usage_level << "}"
       << ",\"after_retry\":{\"usage_bytes\":" << after_retry.usage_bytes << ",\"limit_bytes\":" << after_retry.limit_bytes << ",\"level\":" << after_retry.usage_level << "}"
       << ",\"final\":{\"usage_bytes\":" << final.usage_bytes << ",\"limit_bytes\":" << final.limit_bytes << ",\"level\":" << final.usage_level << "}"
       << ",\"limit_changed\":" << ((baseline.limit_bytes != final.limit_bytes) ? "true" : "false")
       << "}";
    return os.str();
}

std::string HandleMemoryAllocatorMatrix(const std::string& body) {
    std::string allocator = JsonGetString(body, "allocator", "virtualalloc");
    int64_t step_mb = JsonGetInt(body, "step_mb", 256);
    int64_t max_mb = JsonGetInt(body, "max_mb", 6144);
    if (step_mb < 1) step_mb = 1;
    if (step_mb > 512) step_mb = 512;
    if (max_mb < step_mb) max_mb = step_mb;
    if (max_mb > 32768) max_mb = 32768;
    const size_t step_bytes = static_cast<size_t>(step_mb) * 1024ULL * 1024ULL;

    struct Allocation { void* ptr; bool heap; };
    std::vector<Allocation> allocations;
    uint64_t held_bytes = 0;
    DWORD error = 0;
    uint32_t exception = 0;
    auto baseline = UwpGetMemoryStats();
    HANDLE heap = allocator == "heapalloc" ? GetProcessHeap() : nullptr;

    for (int64_t requested = 0; requested < max_mb; requested += step_mb) {
        void* p = allocator == "heapalloc"
            ? HeapAlloc(heap, HEAP_ZERO_MEMORY, step_bytes)
            : VirtualAllocFromApp(nullptr, step_bytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (!p) { error = GetLastError(); break; }
        allocations.push_back({p, allocator == "heapalloc"});
        held_bytes += step_bytes;
        TouchCtx tc{p, step_bytes, 4096};
        if (!RunSehed(TouchSehedThunk, &tc, &exception)) {
            error = exception;
            break;
        }
    }

    auto peak = UwpGetMemoryStats();
    for (auto it = allocations.rbegin(); it != allocations.rend(); ++it) {
        if (it->heap) HeapFree(heap, 0, it->ptr);
        else VirtualFree(it->ptr, 0, MEM_RELEASE);
    }
    auto final = UwpGetMemoryStats();

    std::ostringstream os;
    os << "{\"ok\":true,\"allocator\":\"" << JsonEscape(allocator) << "\""
       << ",\"heap_handle\":\"" << HexU64(reinterpret_cast<uintptr_t>(heap)) << "\""
       << ",\"step_bytes\":" << static_cast<uint64_t>(step_bytes)
       << ",\"held_bytes\":" << held_bytes
       << ",\"error\":" << error
       << ",\"hresult\":\"" << HexU32(error == 0 ? 0 : (error < 0x10000 ? HRESULT_FROM_WIN32(error) : error)) << "\""
       << ",\"exception\":\"" << HexU32(exception) << "\""
       << ",\"baseline\":{\"usage_bytes\":" << baseline.usage_bytes << ",\"limit_bytes\":" << baseline.limit_bytes << ",\"level\":" << baseline.usage_level << "}"
       << ",\"peak\":{\"usage_bytes\":" << peak.usage_bytes << ",\"limit_bytes\":" << peak.limit_bytes << ",\"level\":" << peak.usage_level << "}"
       << ",\"final\":{\"usage_bytes\":" << final.usage_bytes << ",\"limit_bytes\":" << final.limit_bytes << ",\"level\":" << final.usage_level << "}"
       << ",\"unaccounted_bytes\":" << (held_bytes > peak.usage_bytes - baseline.usage_bytes ? held_bytes - (peak.usage_bytes - baseline.usage_bytes) : 0)
       << "}";
    return os.str();
}

std::string HandleDebuggerBoundary(const std::string& body) {
    bool attach = JsonGetBool(body, "attach", true);
    std::string child_arg = JsonGetString(body, "child_arg", "--probe-child");
    auto paths = UwpGetPaths();
    std::wstring executable = Utf8ToWide(paths.installed_location + "\\xbox-probe.exe");
    std::wstring command = L"\"" + executable + L"\" " + Utf8ToWide(child_arg);
    std::vector<wchar_t> command_buffer(command.begin(), command.end());
    command_buffer.push_back(L'\0');

    using FnCreateProcessFromAppW = BOOL(WINAPI*)(LPCWSTR, LPWSTR, LPSECURITY_ATTRIBUTES, LPSECURITY_ATTRIBUTES,
                                                  BOOL, DWORD, LPVOID, LPCWSTR, LPSTARTUPINFOW, LPPROCESS_INFORMATION);
    HMODULE kernelbase = GetModuleHandleW(L"kernelbase.dll");
    auto create_fn = reinterpret_cast<FnCreateProcessFromAppW>(GetProcAddress(kernelbase, "CreateProcessFromAppW"));
    using FnWaitForDebugEvent = BOOL(WINAPI*)(LPDEBUG_EVENT, DWORD);
    using FnContinueDebugEvent = BOOL(WINAPI*)(DWORD, DWORD, DWORD);
    auto wait_debug_fn = reinterpret_cast<FnWaitForDebugEvent>(GetProcAddress(kernelbase, "WaitForDebugEvent"));
    auto continue_debug_fn = reinterpret_cast<FnContinueDebugEvent>(GetProcAddress(kernelbase, "ContinueDebugEvent"));
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    DWORD creation_flags = DEBUG_ONLY_THIS_PROCESS | CREATE_SUSPENDED;
    BOOL created = create_fn ? create_fn(executable.c_str(), command_buffer.data(), nullptr, nullptr,
                                         FALSE, creation_flags, nullptr,
                                         Utf8ToWide(paths.installed_location).c_str(), &si, &pi) : FALSE;
    DWORD create_error = created ? 0 : (create_fn ? GetLastError() : ERROR_PROC_NOT_FOUND);
    DWORD create_debug_event = 0;
    DWORD resume_result = 0;
    bool attach_attempted = false;
    DWORD attach_error = 0;
    bool debug_event_observed = false;
    DWORD event_error = 0;
    if (created) {
        if (!attach) {
            resume_result = ResumeThread(pi.hThread);
        } else {
            attach_attempted = true;
            DEBUG_EVENT event{};
            if (wait_debug_fn && continue_debug_fn && wait_debug_fn(&event, 250)) {
                debug_event_observed = true;
                create_debug_event = event.dwDebugEventCode;
                continue_debug_fn(event.dwProcessId, event.dwThreadId, DBG_CONTINUE);
            } else {
                event_error = wait_debug_fn ? GetLastError() : ERROR_PROC_NOT_FOUND;
            }
            if (ResumeThread(pi.hThread) == static_cast<DWORD>(-1)) attach_error = GetLastError();
        }
    }

    DWORD child_exit = 0;
    DWORD wait_result = 0;
    if (created) {
        Sleep(100);
        GetExitCodeProcess(pi.hProcess, &child_exit);
        wait_result = WaitForSingleObject(pi.hProcess, 500);
        if (wait_result == WAIT_TIMEOUT) {
            TerminateProcess(pi.hProcess, 0xC0000001);
            WaitForSingleObject(pi.hProcess, 1000);
        }
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    auto mem = UwpGetMemoryStats();

    std::ostringstream os;
    os << "{\"ok\":true,\"parent_pid\":" << GetCurrentProcessId()
       << ",\"parent_debugger\":" << (IsDebuggerPresent() ? "true" : "false")
       << ",\"creation_flags\":" << creation_flags
       << ",\"created\":" << (created ? "true" : "false")
       << ",\"create_error\":" << create_error
       << ",\"create_hr\":\"" << HexU32(create_error ? HRESULT_FROM_WIN32(create_error) : 0) << "\""
       << ",\"child_pid\":" << (created ? pi.dwProcessId : 0)
       << ",\"attach_attempted\":" << (attach_attempted ? "true" : "false")
       << ",\"attach_error\":" << attach_error
       << ",\"debug_event_observed\":" << (debug_event_observed ? "true" : "false")
       << ",\"debug_event_code\":" << create_debug_event
       << ",\"debug_event_error\":" << event_error
       << ",\"resume_result\":" << resume_result
       << ",\"wait_result\":" << wait_result
       << ",\"child_exit_code\":" << child_exit
       << ",\"memory\":{\"usage_bytes\":" << mem.usage_bytes << ",\"limit_bytes\":" << mem.limit_bytes << "}}";
    return os.str();
}

std::string HandleSystemObservability() {
    using FnIsProcessInJob = BOOL(WINAPI*)(HANDLE, HANDLE, PBOOL);
    using FnQueryInformationJobObject = BOOL(WINAPI*)(HANDLE, JOBOBJECTINFOCLASS, LPVOID, DWORD, LPDWORD);
    HMODULE kb = GetModuleHandleW(L"kernelbase.dll");
    HMODULE adv = GetModuleHandleW(L"advapi32.dll");
    auto resolve = [](const wchar_t* module, const char* name) {
        HMODULE h = GetModuleHandleW(module);
        return h ? GetProcAddress(h, name) : nullptr;
    };
    FARPROC is_job_exports[] = {
        resolve(L"kernelbase.dll", "IsProcessInJob"),
        resolve(L"kernel32.dll", "IsProcessInJob"),
        resolve(L"api-ms-win-core-job-l1-1-0.dll", "IsProcessInJob")
    };
    FARPROC query_job_exports[] = {
        resolve(L"kernelbase.dll", "QueryInformationJobObject"),
        resolve(L"kernel32.dll", "QueryInformationJobObject"),
        resolve(L"api-ms-win-core-job-l2-1-0.dll", "QueryInformationJobObject"),
        resolve(L"api-ms-win-core-job-l1-1-0.dll", "QueryInformationJobObject")
    };
    FARPROC nt_query_process = resolve(L"ntdll.dll", "NtQueryInformationProcess");
    auto is_job_fn = reinterpret_cast<FnIsProcessInJob>(is_job_exports[0] ? is_job_exports[0] :
                                                       is_job_exports[1] ? is_job_exports[1] : is_job_exports[2]);
    auto query_job_fn = reinterpret_cast<FnQueryInformationJobObject>(query_job_exports[0] ? query_job_exports[0] :
                                                                    query_job_exports[1] ? query_job_exports[1] :
                                                                    query_job_exports[2] ? query_job_exports[2] : query_job_exports[3]);
    auto start_trace_fn = adv ? GetProcAddress(adv, "StartTraceW") : nullptr;

    BOOL in_job = FALSE;
    DWORD job_error = is_job_fn ? (is_job_fn(GetCurrentProcess(), nullptr, &in_job) ? 0 : GetLastError()) : ERROR_PROC_NOT_FOUND;
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    DWORD limits_error = query_job_fn ? ERROR_INVALID_HANDLE : ERROR_PROC_NOT_FOUND;
    // QueryInformationJobObject requires a job handle. IsProcessInJob proves membership,
    // not access to that handle; do not report zero-initialized limits as a measured policy.

    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof(ms);
    auto gms_fn = reinterpret_cast<BOOL(WINAPI*)(LPMEMORYSTATUSEX)>(GetProcAddress(kb, "GlobalMemoryStatusEx"));
    DWORD gms_error = gms_fn ? (gms_fn(&ms) ? 0 : GetLastError()) : ERROR_PROC_NOT_FOUND;

    std::ostringstream os;
    os << "{\"ok\":true,\"pid\":" << GetCurrentProcessId()
       << ",\"in_job\":" << (in_job ? "true" : "false")
       << ",\"job_exports\":{\"is_process_in_job\":{"
       << "\"kernelbase\":" << (is_job_exports[0] ? "true" : "false")
       << ",\"kernel32\":" << (is_job_exports[1] ? "true" : "false")
       << ",\"job_l1_1\":" << (is_job_exports[2] ? "true" : "false") << "}"
       << ",\"query_information_job_object\":{\"kernelbase\":" << (query_job_exports[0] ? "true" : "false")
       << ",\"kernel32\":" << (query_job_exports[1] ? "true" : "false")
       << ",\"job_l2_1\":" << (query_job_exports[2] ? "true" : "false")
       << ",\"job_l1_1\":" << (query_job_exports[3] ? "true" : "false") << "}"
       << ",\"nt_query_information_process\":" << (nt_query_process ? "true" : "false") << "}"
       << ",\"is_process_in_job_error\":" << job_error
       << ",\"job_handle_available\":false"
       << ",\"job_query_error\":" << limits_error
       << ",\"job_limit_flags_measured\":false"
       << ",\"job_limit_flags\":" << limits.BasicLimitInformation.LimitFlags
       << ",\"job_process_memory_limit\":" << limits.ProcessMemoryLimit
       << ",\"job_job_memory_limit\":" << limits.JobMemoryLimit
       << ",\"job_peak_process_memory\":" << limits.PeakProcessMemoryUsed
       << ",\"job_peak_job_memory\":" << limits.PeakJobMemoryUsed
       << ",\"start_trace_export\":" << (start_trace_fn ? "true" : "false")
       << ",\"global_memory_error\":" << gms_error
       << ",\"global_memory\":{\"total_phys_bytes\":" << ms.ullTotalPhys
       << ",\"avail_phys_bytes\":" << ms.ullAvailPhys
       << ",\"total_pagefile_bytes\":" << ms.ullTotalPageFile
       << ",\"avail_pagefile_bytes\":" << ms.ullAvailPageFile << "}}";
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
           << ",\"before_usage_bytes\":" << before.usage_bytes
           << ",\"peak_usage_bytes\":" << peak.usage_bytes
           << ",\"after_usage_bytes\":" << after.usage_bytes
           << ",\"limit_bytes\":" << peak.limit_bytes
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
           << ",\"before_usage_bytes\":" << before.usage_bytes
           << ",\"peak_usage_bytes\":" << peak.usage_bytes
           << ",\"after_usage_bytes\":" << after.usage_bytes
           << ",\"limit_bytes\":" << peak.limit_bytes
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
           << ",\"before_usage_bytes\":" << before.usage_bytes
           << ",\"peak_usage_bytes\":" << peak.usage_bytes
           << ",\"after_usage_bytes\":" << after.usage_bytes
           << ",\"limit_bytes\":" << peak.limit_bytes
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

    // 4. W^X RW->RX, RX->RW (both unexecuted AND after executing native x64 code!), and Dual-View RW/RX
    {
        bool rw_to_rx = false, rx_to_rw_unexec = false, exec_ok = false, rx_to_rw_after_exec = false;
        DWORD err_rx = 0, err_rw_unexec = 0, err_rw_exec = 0;
        int exec_ret = 0;

        // 4a. Unexecuted flip
        void* p = VirtualAllocFromApp(nullptr, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (p) {
            ULONG oldp = 0;
            rw_to_rx = VirtualProtectFromApp(p, 4096, PAGE_EXECUTE_READ, &oldp) != FALSE;
            if (!rw_to_rx) err_rx = GetLastError();
            if (rw_to_rx) {
                rx_to_rw_unexec = VirtualProtectFromApp(p, 4096, PAGE_READWRITE, &oldp) != FALSE;
                if (!rx_to_rw_unexec) err_rw_unexec = GetLastError();
            }
            VirtualFree(p, 0, MEM_RELEASE);
        }

        // 4b. Executed flip: emit `mov eax, ecx; add eax, 42; ret`, run it, THEN try RX->RW!
        void* pe = VirtualAllocFromApp(nullptr, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (pe) {
            static const uint8_t code[] = { 0x89, 0xC8, 0x83, 0xC0, 0x2A, 0xC3 }; // mov eax, ecx; add eax, 42; ret
            std::memcpy(pe, code, sizeof(code));
            ULONG oldp = 0;
            if (VirtualProtectFromApp(pe, 4096, PAGE_EXECUTE_READ, &oldp)) {
                FlushInstructionCache(GetCurrentProcess(), pe, sizeof(code));
                using FnAdd42 = int(*)(int);
                exec_ret = reinterpret_cast<FnAdd42>(pe)(100);
                exec_ok = (exec_ret == 142);
                rx_to_rw_after_exec = VirtualProtectFromApp(pe, 4096, PAGE_READWRITE, &oldp) != FALSE;
                if (!rx_to_rw_after_exec) err_rw_exec = GetLastError();
            }
            VirtualFree(pe, 0, MEM_RELEASE);
        }

        bool dual_ok = false;
        DWORD dual_err = 0;
        int dual_ret = 0;
        HANDLE hm = CreateFileMappingFromApp(INVALID_HANDLE_VALUE, nullptr, PAGE_EXECUTE_READWRITE | SEC_COMMIT, 65536, nullptr);
        if (hm) {
            void* rw = MapViewOfFileFromApp(hm, FILE_MAP_ALL_ACCESS, 0, 65536);
            void* rx = MapViewOfFileFromApp(hm, FILE_MAP_EXECUTE | FILE_MAP_READ, 0, 65536);
            if (rw && rx) {
                static const uint8_t code2[] = { 0x89, 0xC8, 0x83, 0xC0, 0x2A, 0xC3 };
                std::memcpy(rw, code2, sizeof(code2));
                FlushInstructionCache(GetCurrentProcess(), rx, sizeof(code2));
                using FnAdd42 = int(*)(int);
                dual_ret = reinterpret_cast<FnAdd42>(rx)(200);
                dual_ok = (dual_ret == 242);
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
           << ",\"rx_to_rw_unexec\":" << (rx_to_rw_unexec ? "true" : "false")
           << ",\"rx_to_rw_unexec_err\":" << err_rw_unexec
           << ",\"exec_ok\":" << (exec_ok ? "true" : "false")
           << ",\"exec_ret\":" << exec_ret
           << ",\"rx_to_rw_after_exec\":" << (rx_to_rw_after_exec ? "true" : "false")
           << ",\"rx_to_rw_after_exec_err\":" << err_rw_exec
           << ",\"dual_view_ok\":" << (dual_ok ? "true" : "false")
           << ",\"dual_view_ret\":" << dual_ret
           << ",\"dual_view_err\":" << dual_err << "}";
    }

    os << "}";
    return os.str();
}

std::string HandleMemoryCombined(const std::string& body) {
    // Tests simultaneous Private RAM + Disk-backed file_map + D3D12 DEFAULT/UPLOAD GPU heaps
    // AND measures sequential write & read bandwidth (MB/s) for Private RAM vs file_map!
    int64_t private_mb = JsonGetInt(body, "private_mb", 4608);
    int64_t file_mb = JsonGetInt(body, "file_mb", 1024);
    int64_t d3d_max_mb = JsonGetInt(body, "d3d_max_mb", 4096);
    int64_t d3d_step_mb = JsonGetInt(body, "d3d_step_mb", 64);
    int64_t bench_mb = JsonGetInt(body, "bench_mb", 256);
    bool d3d_solo = JsonGetBool(body, "d3d_solo", false);
    if (d3d_step_mb < 16) d3d_step_mb = 16;
    if (bench_mb < 16) bench_mb = 16;
    if (bench_mb > 512) bench_mb = 512;

    const auto start_mem = UwpGetMemoryStats();
    std::ostringstream os;
    os << "{\"ok\":true,\"start_usage_mb\":" << ToMb(start_mem.usage_bytes)
       << ",\"limit_mb\":" << ToMb(start_mem.limit_bytes);

    // Helper: measure sequential 64-bit write & read bandwidth over a buffer.
    auto bench_buf = [](void* ptr, size_t bytes, double* write_mbs, double* read_mbs, uint64_t* sink) {
        auto* p = static_cast<uint64_t*>(ptr);
        size_t n = bytes / sizeof(uint64_t);
        double t0 = QpcNowUs();
        for (size_t i = 0; i < n; ++i) p[i] = i ^ 0xA5A5A5A55A5A5A5AULL;
        double t1 = QpcNowUs();
        uint64_t acc = 0;
        for (size_t i = 0; i < n; ++i) acc += p[i];
        double t2 = QpcNowUs();
        *sink = acc;
        double mb = static_cast<double>(bytes) / (1024.0 * 1024.0);
        *write_mbs = (t1 > t0) ? (mb / ((t1 - t0) / 1e6)) : 0.0;
        *read_mbs  = (t2 > t1) ? (mb / ((t2 - t1) / 1e6)) : 0.0;
    };

    // 1. Bandwidth benchmark: Private RAM vs file_map (cold first-touch vs hot in-RAM cache)
    {
        size_t bbytes = static_cast<size_t>(bench_mb) * 1024ULL * 1024ULL;
        double priv_w = 0, priv_r = 0, fm_cold_w = 0, fm_cold_r = 0, fm_hot_w = 0, fm_hot_r = 0;
        uint64_t sink = 0;

        void* pb = VirtualAllocFromApp(nullptr, bbytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (pb) {
            TouchRegion(pb, bbytes, 4096); // warm page faults
            bench_buf(pb, bbytes, &priv_w, &priv_r, &sink);
            VirtualFree(pb, 0, MEM_RELEASE);
        }

        auto paths = UwpGetPaths();
        std::wstring fpath = Utf8ToWide(paths.temp_folder + "\\xbprobe_bw_bench.bin");
        HANDLE hf = CreateFile2FromAppW(fpath.c_str(), GENERIC_READ | GENERIC_WRITE,
                                        FILE_SHARE_READ | FILE_SHARE_WRITE, CREATE_ALWAYS, nullptr);
        if (hf != INVALID_HANDLE_VALUE) {
            LARGE_INTEGER sz{}; sz.QuadPart = static_cast<LONGLONG>(bbytes);
            if (SetFilePointerEx(hf, sz, nullptr, FILE_BEGIN) && SetEndOfFile(hf)) {
                HANDLE hm = CreateFileMappingFromApp(hf, nullptr, PAGE_READWRITE, bbytes, nullptr);
                if (hm) {
                    void* v = MapViewOfFileFromApp(hm, FILE_MAP_READ | FILE_MAP_WRITE, 0, bbytes);
                    if (v) {
                        bench_buf(v, bbytes, &fm_cold_w, &fm_cold_r, &sink);
                        bench_buf(v, bbytes, &fm_hot_w, &fm_hot_r, &sink);
                        UnmapViewOfFile(v);
                    }
                    CloseHandle(hm);
                }
            }
            CloseHandle(hf);
            DeleteFileFromAppW(fpath.c_str());
        }

        os << ",\"bandwidth_bench\":{\"size_mb\":" << bench_mb
           << ",\"private_ram_write_mbs\":" << priv_w
           << ",\"private_ram_read_mbs\":" << priv_r
           << ",\"file_map_cold_write_mbs\":" << fm_cold_w
           << ",\"file_map_cold_read_mbs\":" << fm_cold_r
           << ",\"file_map_hot_write_mbs\":" << fm_hot_w
           << ",\"file_map_hot_read_mbs\":" << fm_hot_r
           << ",\"checksum\":" << (sink & 0xFFFF) << "}";
    }

    // 2. D3D12 solo DEFAULT heap sweep (does GPU VRAM live inside or outside the 5 GB cap?)
    auto run_d3d_sweep = [&](int64_t max_mb, int64_t step_mb, D3D12_HEAP_TYPE htype,
                             uint64_t* reached_mb_out, HRESULT* fail_hr_out,
                             double* peak_uwp_mb_out, uint64_t* dxgi_usage_mb_out, uint64_t* dxgi_budget_mb_out) {
        *reached_mb_out = 0; *fail_hr_out = S_OK; *peak_uwp_mb_out = 0;
        *dxgi_usage_mb_out = 0; *dxgi_budget_mb_out = 0;

        ComPtr<IDXGIFactory4> factory;
        ComPtr<IDXGIAdapter1> adapter;
        ComPtr<IDXGIAdapter3> adapter3;
        ComPtr<ID3D12Device> dev;
        if (FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory))) ||
            FAILED(factory->EnumAdapters1(0, &adapter)) ||
            FAILED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&dev)))) {
            *fail_hr_out = E_FAIL;
            return;
        }
        adapter.As(&adapter3);

        std::vector<ComPtr<ID3D12Resource>> bufs;
        D3D12_HEAP_PROPERTIES hp{};
        hp.Type = htype;
        D3D12_RESOURCE_DESC rd{};
        rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        rd.Width = static_cast<UINT64>(step_mb) * 1024ULL * 1024ULL;
        rd.Height = 1;
        rd.DepthOrArraySize = 1;
        rd.MipLevels = 1;
        rd.SampleDesc.Count = 1;
        rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        D3D12_RESOURCE_STATES st = (htype == D3D12_HEAP_TYPE_UPLOAD) ? D3D12_RESOURCE_STATE_GENERIC_READ : D3D12_RESOURCE_STATE_COMMON;

        for (int64_t alloc = 0; alloc < max_mb; alloc += step_mb) {
            ComPtr<ID3D12Resource> res;
            HRESULT hr = dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, st, nullptr, IID_PPV_ARGS(&res));
            if (FAILED(hr)) {
                *fail_hr_out = hr;
                break;
            }
            bufs.push_back(std::move(res));
            *reached_mb_out += static_cast<uint64_t>(step_mb);
        }
        auto peak = UwpGetMemoryStats();
        *peak_uwp_mb_out = ToMb(peak.usage_bytes);
        if (adapter3) {
            DXGI_QUERY_VIDEO_MEMORY_INFO info{};
            if (SUCCEEDED(adapter3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info))) {
                *dxgi_usage_mb_out = info.CurrentUsage / (1024ULL * 1024ULL);
                *dxgi_budget_mb_out = info.Budget / (1024ULL * 1024ULL);
            }
        }
        bufs.clear();
    };

    if (d3d_solo) {
        uint64_t def_mb = 0, def_du = 0, def_db = 0;
        HRESULT def_hr = S_OK; double def_peak = 0;
        run_d3d_sweep(d3d_max_mb, d3d_step_mb, D3D12_HEAP_TYPE_DEFAULT, &def_mb, &def_hr, &def_peak, &def_du, &def_db);

        uint64_t up_mb = 0, up_du = 0, up_db = 0;
        HRESULT up_hr = S_OK; double up_peak = 0;
        run_d3d_sweep(d3d_max_mb, d3d_step_mb, D3D12_HEAP_TYPE_UPLOAD, &up_mb, &up_hr, &up_peak, &up_du, &up_db);

        os << ",\"d3d12_solo\":{\"default_reached_mb\":" << def_mb
           << ",\"default_stop_hr\":\"" << HexU32(static_cast<uint32_t>(def_hr)) << "\""
           << ",\"default_peak_app_mb\":" << def_peak
           << ",\"default_dxgi_usage_mb\":" << def_du
           << ",\"default_dxgi_budget_mb\":" << def_db
           << ",\"upload_reached_mb\":" << up_mb
           << ",\"upload_stop_hr\":\"" << HexU32(static_cast<uint32_t>(up_hr)) << "\""
           << ",\"upload_peak_app_mb\":" << up_peak
           << ",\"upload_dxgi_usage_mb\":" << up_du
           << ",\"upload_dxgi_budget_mb\":" << up_db << "}";
    }

    // 3. Combined simultaneous hold: Private RAM + file_map + D3D12 DEFAULT on top!
    {
        std::vector<void*> priv_ptrs;
        uint64_t priv_held_mb = 0;
        DWORD priv_err = 0;
        const size_t chunk = 128ULL * 1024ULL * 1024ULL;

        for (int64_t m = 0; m < private_mb; m += 128) {
            void* p = VirtualAllocFromApp(nullptr, chunk, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
            if (!p) { priv_err = GetLastError(); break; }
            TouchRegion(p, chunk, 4096);
            priv_ptrs.push_back(p);
            priv_held_mb += 128;
        }
        auto after_priv = UwpGetMemoryStats();

        // Hold simultaneous disk-backed file_map on top of private RAM
        auto paths = UwpGetPaths();
        std::wstring fpath = Utf8ToWide(paths.temp_folder + "\\xbprobe_combined_mmap.bin");
        HANDLE hf = INVALID_HANDLE_VALUE, hm = nullptr;
        std::vector<void*> fm_views;
        uint64_t fm_held_mb = 0;
        DWORD fm_err = 0;
        if (file_mb > 0) {
            uint64_t fbytes = static_cast<uint64_t>(file_mb) * 1024ULL * 1024ULL;
            hf = CreateFile2FromAppW(fpath.c_str(), GENERIC_READ | GENERIC_WRITE,
                                     FILE_SHARE_READ | FILE_SHARE_WRITE, CREATE_ALWAYS, nullptr);
            if (hf != INVALID_HANDLE_VALUE) {
                LARGE_INTEGER sz{}; sz.QuadPart = static_cast<LONGLONG>(fbytes);
                if (SetFilePointerEx(hf, sz, nullptr, FILE_BEGIN) && SetEndOfFile(hf)) {
                    hm = CreateFileMappingFromApp(hf, nullptr, PAGE_READWRITE, fbytes, nullptr);
                    if (hm) {
                        for (int64_t m = 0; m < file_mb; m += 128) {
                            void* v = MapViewOfFileFromApp(hm, FILE_MAP_READ | FILE_MAP_WRITE, static_cast<uint64_t>(m) * 1024ULL * 1024ULL, chunk);
                            if (!v) { fm_err = GetLastError(); break; }
                            TouchRegion(v, chunk, 4096);
                            fm_views.push_back(v);
                            fm_held_mb += 128;
                        }
                    } else fm_err = GetLastError();
                } else fm_err = GetLastError();
            } else fm_err = GetLastError();
        }
        auto after_fm = UwpGetMemoryStats();

        // Now sweep D3D12 DEFAULT resources while holding BOTH Private RAM + file_map!
        uint64_t d3d_on_top_mb = 0, d3d_du = 0, d3d_db = 0;
        HRESULT d3d_hr = S_OK; double d3d_peak = 0;
        run_d3d_sweep(d3d_max_mb, d3d_step_mb, D3D12_HEAP_TYPE_DEFAULT, &d3d_on_top_mb, &d3d_hr, &d3d_peak, &d3d_du, &d3d_db);

        // Clean up everything safely
        for (void* v : fm_views) UnmapViewOfFile(v);
        if (hm) CloseHandle(hm);
        if (hf != INVALID_HANDLE_VALUE) { CloseHandle(hf); DeleteFileFromAppW(fpath.c_str()); }
        for (void* p : priv_ptrs) VirtualFree(p, 0, MEM_RELEASE);
        auto end_mem = UwpGetMemoryStats();

        os << ",\"combined\":{\"private_held_mb\":" << priv_held_mb
           << ",\"private_err\":" << priv_err
           << ",\"after_private_usage_mb\":" << ToMb(after_priv.usage_bytes)
           << ",\"file_map_held_mb\":" << fm_held_mb
           << ",\"file_map_err\":" << fm_err
           << ",\"after_file_map_usage_mb\":" << ToMb(after_fm.usage_bytes)
           << ",\"d3d12_default_on_top_mb\":" << d3d_on_top_mb
           << ",\"d3d12_stop_hr\":\"" << HexU32(static_cast<uint32_t>(d3d_hr)) << "\""
           << ",\"peak_total_held_mb\":" << (priv_held_mb + fm_held_mb + d3d_on_top_mb)
           << ",\"peak_app_usage_mb\":" << d3d_peak
           << ",\"dxgi_usage_mb\":" << d3d_du
           << ",\"dxgi_budget_mb\":" << d3d_db
           << ",\"end_usage_mb\":" << ToMb(end_mem.usage_bytes) << "}";
    }

    os << "}";
    return os.str();
}

std::string HandleMemoryCacheSize(const std::string& body) {
    // Measures how much physical RAM the Xbox OS file cache actually gives a rolling file_map!
    // Holds `private_mb` of private RAM, writes `total_mb` across 128 MB rolling windows,
    // then immediately re-reads from window 0 -> N and reports MB/s per window!
    // ~10-15 GB/s = STILL IN PHYSICAL RAM; ~1-3 GB/s = EVICTED TO NVME SSD!
    int64_t private_mb = JsonGetInt(body, "private_mb", 0);
    int64_t total_mb = JsonGetInt(body, "total_mb", 4096);
    int64_t step_mb = JsonGetInt(body, "step_mb", 128);
    if (step_mb < 64) step_mb = 64;
    if (step_mb > 256) step_mb = 256;
    if (total_mb < step_mb) total_mb = step_mb;
    if (total_mb > 8192) total_mb = 8192;

    std::vector<void*> priv_ptrs;
    uint64_t priv_held = 0;
    const size_t pchunk = 128ULL * 1024ULL * 1024ULL;
    for (int64_t m = 0; m < private_mb; m += 128) {
        void* p = VirtualAllocFromApp(nullptr, pchunk, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (!p) break;
        TouchRegion(p, pchunk, 4096);
        priv_ptrs.push_back(p);
        priv_held += 128;
    }

    auto paths = UwpGetPaths();
    std::wstring fpath = Utf8ToWide(paths.temp_folder + "\\xbprobe_cachesize.bin");
    const uint64_t total_bytes = static_cast<uint64_t>(total_mb) * 1024ULL * 1024ULL;
    const size_t step_bytes = static_cast<size_t>(step_mb) * 1024ULL * 1024ULL;
    const size_t num_steps = static_cast<size_t>(total_mb / step_mb);

    HANDLE hf = CreateFile2FromAppW(fpath.c_str(), GENERIC_READ | GENERIC_WRITE,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE, CREATE_ALWAYS, nullptr);
    if (hf == INVALID_HANDLE_VALUE) {
        for (void* p : priv_ptrs) VirtualFree(p, 0, MEM_RELEASE);
        return "{\"ok\":false,\"stage\":\"CreateFile2FromAppW\",\"err\":" + std::to_string(GetLastError()) + "}";
    }
    LARGE_INTEGER sz{}; sz.QuadPart = static_cast<LONGLONG>(total_bytes);
    if (!SetFilePointerEx(hf, sz, nullptr, FILE_BEGIN) || !SetEndOfFile(hf)) {
        DWORD err = GetLastError();
        CloseHandle(hf); DeleteFileFromAppW(fpath.c_str());
        for (void* p : priv_ptrs) VirtualFree(p, 0, MEM_RELEASE);
        return "{\"ok\":false,\"stage\":\"SetEndOfFile\",\"err\":" + std::to_string(err) + "}";
    }
    HANDLE hm = CreateFileMappingFromApp(hf, nullptr, PAGE_READWRITE, total_bytes, nullptr);
    if (!hm) {
        DWORD err = GetLastError();
        CloseHandle(hf); DeleteFileFromAppW(fpath.c_str());
        for (void* p : priv_ptrs) VirtualFree(p, 0, MEM_RELEASE);
        return "{\"ok\":false,\"stage\":\"CreateFileMappingFromApp\",\"err\":" + std::to_string(err) + "}";
    }

    // Pass 1: Write every 64-bit word across all windows (0 .. total_mb)
    double t_w0 = QpcNowUs();
    for (size_t i = 0; i < num_steps; ++i) {
        void* v = MapViewOfFileFromApp(hm, FILE_MAP_READ | FILE_MAP_WRITE, static_cast<uint64_t>(i) * step_bytes, step_bytes);
        if (!v) break;
        auto* p = static_cast<uint64_t*>(v);
        size_t n = step_bytes / sizeof(uint64_t);
        uint64_t tag = static_cast<uint64_t>(i + 1) << 40;
        for (size_t j = 0; j < n; ++j) p[j] = tag | j;
        UnmapViewOfFile(v);
    }
    double write_total_s = (QpcNowUs() - t_w0) / 1e6;
    auto mid_mem = UwpGetMemoryStats();

    // Pass 2: Re-read from window 0 (oldest!) -> num_steps-1 (newest!), measuring MB/s per window!
    std::vector<double> reread_mbs;
    reread_mbs.reserve(num_steps);
    uint64_t sink = 0;
    double t_r0 = QpcNowUs();
    for (size_t i = 0; i < num_steps; ++i) {
        double tw0 = QpcNowUs();
        void* v = MapViewOfFileFromApp(hm, FILE_MAP_READ, static_cast<uint64_t>(i) * step_bytes, step_bytes);
        if (!v) { reread_mbs.push_back(-1.0); continue; }
        auto* p = static_cast<const uint64_t*>(v);
        size_t n = step_bytes / sizeof(uint64_t);
        uint64_t acc = 0;
        for (size_t j = 0; j < n; ++j) acc += p[j];
        sink ^= acc;
        UnmapViewOfFile(v);
        double dt_s = (QpcNowUs() - tw0) / 1e6;
        reread_mbs.push_back(dt_s > 0 ? (static_cast<double>(step_mb) / dt_s) : 0.0);
    }
    double reread_total_s = (QpcNowUs() - t_r0) / 1e6;

    CloseHandle(hm);
    CloseHandle(hf);
    DeleteFileFromAppW(fpath.c_str());
    for (void* p : priv_ptrs) VirtualFree(p, 0, MEM_RELEASE);

    std::ostringstream os;
    os << "{\"ok\":true,\"private_held_mb\":" << priv_held
       << ",\"total_file_mb\":" << total_mb
       << ",\"step_mb\":" << step_mb
       << ",\"mid_app_usage_mb\":" << ToMb(mid_mem.usage_bytes)
       << ",\"write_avg_mbs\":" << (write_total_s > 0 ? (static_cast<double>(total_mb) / write_total_s) : 0.0)
       << ",\"reread_avg_mbs\":" << (reread_total_s > 0 ? (static_cast<double>(total_mb) / reread_total_s) : 0.0)
       << ",\"checksum\":" << (sink & 0xFFFF)
       << ",\"reread_window_mbs\":[";
    for (size_t i = 0; i < reread_mbs.size(); ++i) {
        if (i > 0) os << ',';
        os << static_cast<int>(reread_mbs[i]);
    }
    os << "]}";
    return os.str();
}

std::string HandleMemoryDeep(const std::string& body) {
    // Exhaustive legitimate Win32/NT/DXGI/D3D12 memory inspection:
    // 1. GetPhysicallyInstalledSystemMemory + QueryInformationJobObject (JobObjectExtendedLimitInformation)
    // 2. GetDiskFreeSpaceExW on TempState (Q:\)
    // 3. DXGI LOCAL & NON_LOCAL segments + D3D12 CUSTOM heaps (L0 vs L1)
    // 4. AllocateUserPhysicalPages (AWE), SEC_RESERVE 16 GB sparse section, MEM_WRITE_WATCH,
    //    NtQuerySystemInformation (SystemBasicInformation -> NumberOfPhysicalPages!)
    // 5. Hot in-view file_map bandwidth knee (128, 256, 512, 768, 1024 MB while holding private_mb!)
    int64_t private_mb = JsonGetInt(body, "private_mb", 0);
    std::ostringstream os;
    os << "{\"ok\":true";

    HMODULE kb = GetModuleHandleW(L"kernelbase.dll");
    HMODULE nt = GetModuleHandleW(L"ntdll.dll");

    // 1. NtQuerySystemInformation(SystemBasicInformation=0) -> TRUE kernel physical page count of the VM!
    {
        struct SYSTEM_BASIC_INFORMATION_MINI {
            ULONG Reserved;
            ULONG TimerResolution;
            ULONG PageSize;
            ULONG NumberOfPhysicalPages;
            ULONG LowestPhysicalPageNumber;
            ULONG HighestPhysicalPageNumber;
            ULONG AllocationGranularity;
            ULONG_PTR MinimumUserModeAddress;
            ULONG_PTR MaximumUserModeAddress;
            ULONG_PTR ActiveProcessorsAffinityMask;
            CCHAR NumberOfProcessors;
        };
        using FnNtQuerySysInfo = LONG(NTAPI*)(ULONG, PVOID, ULONG, PULONG);
        bool avail = false;
        LONG status = -1;
        SYSTEM_BASIC_INFORMATION_MINI sbi{};
        if (nt) {
            auto fn = reinterpret_cast<FnNtQuerySysInfo>(GetProcAddress(nt, "NtQuerySystemInformation"));
            if (fn) {
                avail = true;
                ULONG retlen = 0;
                status = fn(0, &sbi, sizeof(sbi), &retlen);
            }
        }
        double vm_phys_mb = (status == 0)
            ? (static_cast<double>(sbi.NumberOfPhysicalPages) * sbi.PageSize / (1024.0 * 1024.0))
            : 0.0;
        os << ",\"nt_system_basic_info\":{\"available\":" << (avail ? "true" : "false")
           << ",\"ntstatus\":\"" << HexU32(static_cast<uint32_t>(status)) << "\""
           << ",\"page_size\":" << sbi.PageSize
           << ",\"num_physical_pages\":" << sbi.NumberOfPhysicalPages
           << ",\"vm_physical_ram_mb\":" << vm_phys_mb
           << ",\"highest_phys_page\":" << sbi.HighestPhysicalPageNumber
           << ",\"processors\":" << static_cast<int>(sbi.NumberOfProcessors) << "}";
    }

    // 2. GetPhysicallyInstalledSystemMemory + JobObjectExtendedLimitInformation
    {
        using FnPhysMem = BOOL(WINAPI*)(PULONGLONG);
        ULONGLONG kb_installed = 0;
        bool pm_ok = false;
        DWORD pm_err = 0;
        if (kb) {
            auto fn = reinterpret_cast<FnPhysMem>(GetProcAddress(kb, "GetPhysicallyInstalledSystemMemory"));
            if (fn) {
                pm_ok = fn(&kb_installed) != FALSE;
                if (!pm_ok) pm_err = GetLastError();
            }
        }

        using FnQueryJob = BOOL(WINAPI*)(HANDLE, JOBOBJECTINFOCLASS, LPVOID, DWORD, LPDWORD);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli{};
        bool job_ok = false;
        DWORD job_err = 0;
        if (kb) {
            auto fn = reinterpret_cast<FnQueryJob>(GetProcAddress(kb, "QueryInformationJobObject"));
            if (fn) {
                DWORD ret = 0;
                job_ok = fn(nullptr, JobObjectExtendedLimitInformation, &jeli, sizeof(jeli), &ret) != FALSE;
                if (!job_ok) job_err = GetLastError();
            }
        }
        os << ",\"os_limits\":{\"phys_installed_ok\":" << (pm_ok ? "true" : "false")
           << ",\"phys_installed_mb\":" << (static_cast<double>(kb_installed) / 1024.0)
           << ",\"phys_installed_err\":" << pm_err
           << ",\"job_query_ok\":" << (job_ok ? "true" : "false")
           << ",\"job_query_err\":" << job_err
           << ",\"job_flags\":\"" << HexU32(jeli.BasicLimitInformation.LimitFlags) << "\""
           << ",\"job_process_mem_limit_mb\":" << ToMb(jeli.ProcessMemoryLimit)
           << ",\"job_total_mem_limit_mb\":" << ToMb(jeli.JobMemoryLimit)
           << ",\"job_peak_process_mb\":" << ToMb(jeli.PeakProcessMemoryUsed)
           << ",\"job_peak_job_mb\":" << ToMb(jeli.PeakJobMemoryUsed) << "}";
    }

    // 3. TempState (Q:\) free disk space
    {
        auto paths = UwpGetPaths();
        ULARGE_INTEGER avail{}, total{}, free_b{};
        BOOL ok = GetDiskFreeSpaceExW(Utf8ToWide(paths.temp_folder).c_str(), &avail, &total, &free_b);
        os << ",\"temp_disk\":{\"ok\":" << (ok ? "true" : "false")
           << ",\"avail_gb\":" << (static_cast<double>(avail.QuadPart) / (1024.0 * 1024.0 * 1024.0))
           << ",\"total_gb\":" << (static_cast<double>(total.QuadPart) / (1024.0 * 1024.0 * 1024.0)) << "}";
    }

    // 4. DXGI LOCAL + NON_LOCAL segments & D3D12 CUSTOM heaps (L0 vs L1)
    {
        ComPtr<IDXGIFactory4> factory;
        ComPtr<IDXGIAdapter1> adapter;
        ComPtr<IDXGIAdapter3> adapter3;
        ComPtr<ID3D12Device> dev;
        DXGI_QUERY_VIDEO_MEMORY_INFO loc{}, nonloc{};
        HRESULT hr_loc = E_FAIL, hr_nonloc = E_FAIL;
        HRESULT hr_l0 = E_FAIL, hr_l1 = E_FAIL;
        if (SUCCEEDED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory))) &&
            SUCCEEDED(factory->EnumAdapters1(0, &adapter))) {
            if (SUCCEEDED(adapter.As(&adapter3))) {
                hr_loc = adapter3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &loc);
                hr_nonloc = adapter3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &nonloc);
            }
            if (SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&dev)))) {
                D3D12_RESOURCE_DESC rd{};
                rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
                rd.Width = 64ULL * 1024ULL * 1024ULL;
                rd.Height = 1; rd.DepthOrArraySize = 1; rd.MipLevels = 1;
                rd.SampleDesc.Count = 1; rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

                D3D12_HEAP_PROPERTIES hp0{};
                hp0.Type = D3D12_HEAP_TYPE_CUSTOM;
                hp0.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_NOT_AVAILABLE;
                hp0.MemoryPoolPreference = D3D12_MEMORY_POOL_L0;
                ComPtr<ID3D12Resource> r0, r1;
                hr_l0 = dev->CreateCommittedResource(&hp0, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&r0));

                D3D12_HEAP_PROPERTIES hp1 = hp0;
                hp1.MemoryPoolPreference = D3D12_MEMORY_POOL_L1;
                hr_l1 = dev->CreateCommittedResource(&hp1, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&r1));
            }
        }
        os << ",\"dxgi_segments\":{\"local_hr\":\"" << HexU32(static_cast<uint32_t>(hr_loc)) << "\""
           << ",\"local_budget_mb\":" << ToMb(loc.Budget)
           << ",\"local_usage_mb\":" << ToMb(loc.CurrentUsage)
           << ",\"non_local_hr\":\"" << HexU32(static_cast<uint32_t>(hr_nonloc)) << "\""
           << ",\"non_local_budget_mb\":" << ToMb(nonloc.Budget)
           << ",\"non_local_usage_mb\":" << ToMb(nonloc.CurrentUsage)
           << ",\"d3d12_custom_l0_hr\":\"" << HexU32(static_cast<uint32_t>(hr_l0)) << "\""
           << ",\"d3d12_custom_l1_hr\":\"" << HexU32(static_cast<uint32_t>(hr_l1)) << "\"}";
    }

    // 5. Special Win32 allocation mechanisms: AWE, SEC_RESERVE 16 GB sparse section, MEM_WRITE_WATCH
    {
        using FnAwe = BOOL(WINAPI*)(HANDLE, PULONG_PTR, PULONG_PTR);
        bool awe_avail = false, awe_ok = false;
        DWORD awe_err = 0;
        if (kb) {
            auto fn = reinterpret_cast<FnAwe>(GetProcAddress(kb, "AllocateUserPhysicalPages"));
            if (fn) {
                awe_avail = true;
                ULONG_PTR pages = 16;
                ULONG_PTR pfns[16] = {};
                awe_ok = fn(GetCurrentProcess(), &pages, pfns) != FALSE;
                if (!awe_ok) awe_err = GetLastError();
            }
        }

        // 16 GB SEC_RESERVE anonymous section (does sparse reserve work without commit?)
        HANDLE h_sec = CreateFileMappingFromApp(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE | SEC_RESERVE,
                                                16ULL * 1024ULL * 1024ULL * 1024ULL, nullptr);
        DWORD sec_err = h_sec ? 0 : GetLastError();
        if (h_sec) CloseHandle(h_sec);

        // MEM_WRITE_WATCH (useful for emulator dirty-page tracking / fastmem!)
        void* ww = VirtualAllocFromApp(nullptr, 64 * 1024, MEM_RESERVE | MEM_COMMIT | MEM_WRITE_WATCH, PAGE_READWRITE);
        DWORD ww_err = ww ? 0 : GetLastError();
        if (ww) VirtualFree(ww, 0, MEM_RELEASE);

        os << ",\"special_apis\":{\"awe_avail\":" << (awe_avail ? "true" : "false")
           << ",\"awe_ok\":" << (awe_ok ? "true" : "false")
           << ",\"awe_err\":" << awe_err
           << ",\"sec_reserve_16gb_ok\":" << (h_sec ? "true" : "false")
           << ",\"sec_reserve_16gb_err\":" << sec_err
           << ",\"write_watch_ok\":" << (ww ? "true" : "false")
           << ",\"write_watch_err\":" << ww_err << "}";
    }

    // 6. Hot in-view file_map bandwidth knee (128, 256, 512, 768, 1024 MB kept mapped & hot!)
    {
        std::vector<void*> priv_ptrs;
        const size_t pchunk = 128ULL * 1024ULL * 1024ULL;
        for (int64_t m = 0; m < private_mb; m += 128) {
            void* p = VirtualAllocFromApp(nullptr, pchunk, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
            if (!p) break;
            TouchRegion(p, pchunk, 4096);
            priv_ptrs.push_back(p);
        }

        auto paths = UwpGetPaths();
        std::wstring fpath = Utf8ToWide(paths.temp_folder + "\\xbprobe_hot_knee.bin");
        const uint64_t max_bytes = 1024ULL * 1024ULL * 1024ULL;
        HANDLE hf = CreateFile2FromAppW(fpath.c_str(), GENERIC_READ | GENERIC_WRITE,
                                        FILE_SHARE_READ | FILE_SHARE_WRITE, CREATE_ALWAYS, nullptr);
        os << ",\"hot_file_map_knee\":{\"private_held_mb\":" << (priv_ptrs.size() * 128) << ",\"points\":[";
        if (hf != INVALID_HANDLE_VALUE) {
            LARGE_INTEGER sz{}; sz.QuadPart = static_cast<LONGLONG>(max_bytes);
            if (SetFilePointerEx(hf, sz, nullptr, FILE_BEGIN) && SetEndOfFile(hf)) {
                HANDLE hm = CreateFileMappingFromApp(hf, nullptr, PAGE_READWRITE, max_bytes, nullptr);
                if (hm) {
                    const uint64_t sizes[] = { 128, 256, 512, 768, 1024 };
                    uint64_t sink = 0;
                    for (size_t idx = 0; idx < 5; ++idx) {
                        uint64_t mb = sizes[idx];
                        size_t bytes = static_cast<size_t>(mb) * 1024ULL * 1024ULL;
                        void* v = MapViewOfFileFromApp(hm, FILE_MAP_READ | FILE_MAP_WRITE, 0, bytes);
                        if (idx > 0) os << ',';
                        if (!v) {
                            os << "{\"mb\":" << mb << ",\"ok\":false,\"err\":" << GetLastError() << "}";
                            continue;
                        }
                        auto* p = static_cast<uint64_t*>(v);
                        size_t n = bytes / sizeof(uint64_t);
                        // Warm write
                        for (size_t i = 0; i < n; ++i) p[i] = i;
                        // Measure hot read (prevent /O2 dead-code elimination by emitting checksum)
                        double t0 = QpcNowUs();
                        uint64_t acc = 0;
                        const volatile uint64_t* vp = p;
                        for (size_t i = 0; i < n; i += 8) {
                            acc += vp[i] + vp[i + 1] + vp[i + 2] + vp[i + 3] +
                                   vp[i + 4] + vp[i + 5] + vp[i + 6] + vp[i + 7];
                        }
                        double t1 = QpcNowUs();
                        sink ^= acc;
                        double read_mbs = (t1 > t0) ? (static_cast<double>(mb) / ((t1 - t0) / 1e6)) : 0.0;
                        auto cur = UwpGetMemoryStats();
                        UnmapViewOfFile(v);
                        os << "{\"mb\":" << mb << ",\"ok\":true,\"hot_read_mbs\":" << static_cast<int64_t>(read_mbs)
                           << ",\"checksum\":" << (acc & 0xFFFF)
                           << ",\"app_usage_mb\":" << ToMb(cur.usage_bytes) << "}";
                    }
                    (void)sink;
                    CloseHandle(hm);
                }
            }
            CloseHandle(hf);
            DeleteFileFromAppW(fpath.c_str());
        }
        os << "]}";
        for (void* p : priv_ptrs) VirtualFree(p, 0, MEM_RELEASE);
    }

    os << "}";
    return os.str();
}

namespace {

struct PagerState {
    uint8_t* base = nullptr;
    size_t total_bytes = 0;
    size_t chunk_bytes = 64 * 1024;
    size_t max_resident_chunks = 64; // e.g., 4 MB resident window backing 8 GB flat VA!
    std::vector<size_t> lru_ring;
    size_t lru_pos = 0;
    uint64_t faults = 0;
    uint64_t decommits = 0;
    uint64_t commit_failures = 0;
    bool active = false;
};

PagerState* g_pager = nullptr;

LONG WINAPI PagerVehHandler(EXCEPTION_POINTERS* ep) {
    PagerState* ps = g_pager;
    if (!ps || !ps->active || !ep || !ep->ExceptionRecord) return EXCEPTION_CONTINUE_SEARCH;
    if (ep->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) return EXCEPTION_CONTINUE_SEARCH;
    if (ep->ExceptionRecord->NumberParameters < 2) return EXCEPTION_CONTINUE_SEARCH;

    uintptr_t fault_addr = static_cast<uintptr_t>(ep->ExceptionRecord->ExceptionInformation[1]);
    uintptr_t base_addr = reinterpret_cast<uintptr_t>(ps->base);
    if (fault_addr < base_addr || fault_addr >= base_addr + ps->total_bytes) {
        return EXCEPTION_CONTINUE_SEARCH;
    }

    size_t chunk_idx = static_cast<size_t>((fault_addr - base_addr) / ps->chunk_bytes);
    uint8_t* chunk_ptr = ps->base + chunk_idx * ps->chunk_bytes;

    // Evict oldest resident chunk via MEM_DECOMMIT if window full
    if (ps->lru_ring.size() >= ps->max_resident_chunks) {
        size_t victim_idx = ps->lru_ring[ps->lru_pos];
        if (victim_idx != chunk_idx) {
            VirtualFree(ps->base + victim_idx * ps->chunk_bytes, ps->chunk_bytes, MEM_DECOMMIT);
            ++ps->decommits;
        }
        ps->lru_ring[ps->lru_pos] = chunk_idx;
        ps->lru_pos = (ps->lru_pos + 1) % ps->max_resident_chunks;
    } else {
        ps->lru_ring.push_back(chunk_idx);
    }

    void* c = VirtualAllocFromApp(chunk_ptr, ps->chunk_bytes, MEM_COMMIT, PAGE_READWRITE);
    if (!c) {
        ++ps->commit_failures;
        return EXCEPTION_CONTINUE_SEARCH;
    }
    ++ps->faults;
    return EXCEPTION_CONTINUE_EXECUTION;
}

} // namespace

std::string HandleMemoryPager(const std::string& body) {
    // Proves whether transparent user-mode demand paging (8 GB+ flat VA backed by small
    // physical RAM window + MEM_DECOMMIT + VEH + GetWriteWatch + fast RLE/LZ-style zram)
    // works on retail Xbox Series X without debugger!
    int64_t virtual_gb = JsonGetInt(body, "virtual_gb", 8);
    int64_t fault_count = JsonGetInt(body, "faults", 512);
    if (virtual_gb < 1) virtual_gb = 1;
    if (virtual_gb > 16) virtual_gb = 16;
    if (fault_count < 16) fault_count = 16;
    if (fault_count > 4096) fault_count = 4096;

    std::ostringstream os;
    os << "{\"ok\":true";

    // 1. Test MEM_DECOMMIT commit-charge reclamation directly on AppMemoryUsage!
    {
        const size_t sz = 512ULL * 1024ULL * 1024ULL;
        auto m0 = UwpGetMemoryStats();
        void* p = VirtualAllocFromApp(nullptr, sz, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (p) TouchRegion(p, sz, 4096);
        auto m1 = UwpGetMemoryStats();
        BOOL decomm_ok = p ? VirtualFree(p, sz, MEM_DECOMMIT) : FALSE;
        auto m2 = UwpGetMemoryStats();
        if (p) VirtualFree(p, 0, MEM_RELEASE);
        auto m3 = UwpGetMemoryStats();
        os << ",\"decommit_reclaim\":{\"alloc_mb\":512"
           << ",\"before_mb\":" << ToMb(m0.usage_bytes)
           << ",\"after_commit_mb\":" << ToMb(m1.usage_bytes)
           << ",\"decommit_ok\":" << (decomm_ok ? "true" : "false")
           << ",\"after_decommit_mb\":" << ToMb(m2.usage_bytes)
           << ",\"after_release_mb\":" << ToMb(m3.usage_bytes)
           << ",\"reclaimed_immediately\":" << ((ToMb(m1.usage_bytes) - ToMb(m2.usage_bytes)) > 400.0 ? "true" : "false") << "}";
    }

    // 2. Test GetWriteWatch dirty-page tracking dynamically
    {
        using FnGetWriteWatch = UINT(WINAPI*)(DWORD, PVOID, SIZE_T, PVOID*, ULONG_PTR*, LPDWORD);
        HMODULE kb = GetModuleHandleW(L"kernelbase.dll");
        auto fnWW = kb ? reinterpret_cast<FnGetWriteWatch>(GetProcAddress(kb, "GetWriteWatch")) : nullptr;
        bool ww_ok = false;
        ULONG_PTR dirty_count = 0;
        DWORD gran = 0;
        if (fnWW) {
            void* p = VirtualAllocFromApp(nullptr, 256 * 1024, MEM_RESERVE | MEM_COMMIT | MEM_WRITE_WATCH, PAGE_READWRITE);
            if (p) {
                // Dirty exactly 5 distinct 4 KB pages
                auto* b = static_cast<volatile uint8_t*>(p);
                b[0] = 1; b[4096 * 3] = 2; b[4096 * 10] = 3; b[4096 * 20] = 4; b[4096 * 63] = 5;
                void* addrs[64] = {};
                dirty_count = 64;
                UINT rc = fnWW(WRITE_WATCH_FLAG_RESET, p, 256 * 1024, addrs, &dirty_count, &gran);
                ww_ok = (rc == 0 && dirty_count == 5);
                VirtualFree(p, 0, MEM_RELEASE);
            }
        }
        os << ",\"write_watch\":{\"api_found\":" << (fnWW ? "true" : "false")
           << ",\"ok\":" << (ww_ok ? "true" : "false")
           << ",\"dirty_pages_detected\":" << static_cast<uint64_t>(dirty_count)
           << ",\"granularity\":" << gran << "}";
    }

    // 3. Test transparent 8 GB flat VA demand paging via RtlAddVectoredExceptionHandler!
    {
        using FnAddVeh = PVOID(NTAPI*)(ULONG, PVECTORED_EXCEPTION_HANDLER);
        using FnRemVeh = ULONG(NTAPI*)(PVOID);
        HMODULE nt = GetModuleHandleW(L"ntdll.dll");
        HMODULE kb = GetModuleHandleW(L"kernelbase.dll");
        auto fnAdd = kb ? reinterpret_cast<FnAddVeh>(GetProcAddress(kb, "AddVectoredExceptionHandler")) : nullptr;
        auto fnRem = kb ? reinterpret_cast<FnRemVeh>(GetProcAddress(kb, "RemoveVectoredExceptionHandler")) : nullptr;
        const char* veh_src = "kernelbase";
        if (!fnAdd && nt) {
            fnAdd = reinterpret_cast<FnAddVeh>(GetProcAddress(nt, "RtlAddVectoredExceptionHandler"));
            fnRem = reinterpret_cast<FnRemVeh>(GetProcAddress(nt, "RtlRemoveVectoredExceptionHandler"));
            veh_src = "ntdll";
        }

        const size_t total_va = static_cast<size_t>(virtual_gb) * 1024ULL * 1024ULL * 1024ULL;
        void* arena = VirtualAllocFromApp(nullptr, total_va, MEM_RESERVE, PAGE_NOACCESS);
        auto mem_before = UwpGetMemoryStats();

        bool pager_ok = false;
        uint32_t seh_exc = 0;
        double avg_fault_us = 0.0;
        PagerState ps{};
        ps.base = static_cast<uint8_t*>(arena);
        ps.total_bytes = total_va;
        ps.chunk_bytes = 64 * 1024;
        ps.max_resident_chunks = 64; // 4 MB resident window backing entire 8 GB VA!

        if (fnAdd && fnRem && arena) {
            g_pager = &ps;
            ps.active = true;
            PVOID vh = fnAdd(1, PagerVehHandler);
            if (vh) {
                struct RunCtx {
                    uint8_t* base;
                    size_t total_va;
                    int64_t count;
                    bool verified;
                    double elapsed_us;
                } rctx{ static_cast<uint8_t*>(arena), total_va, fault_count, true, 0.0 };

                auto touch_stride_fn = [](void* ptr) {
                    auto* c = static_cast<RunCtx*>(ptr);
                    size_t stride = c->total_va / static_cast<size_t>(c->count);
                    stride &= ~static_cast<size_t>(65535);
                    if (stride < 65536) stride = 65536;
                    double t0 = QpcNowUs();
                    for (int64_t i = 0; i < c->count; ++i) {
                        volatile uint64_t* cell = reinterpret_cast<volatile uint64_t*>(c->base + static_cast<size_t>(i) * stride);
                        uint64_t magic = 0x5A5A000000000000ULL | static_cast<uint64_t>(i);
                        *cell = magic;
                        if (*cell != magic) c->verified = false;
                    }
                    c->elapsed_us = QpcNowUs() - t0;
                };

                bool no_crash = RunSehed(touch_stride_fn, &rctx, &seh_exc);
                pager_ok = no_crash && rctx.verified && ps.faults == static_cast<uint64_t>(fault_count);
                avg_fault_us = (ps.faults > 0) ? (rctx.elapsed_us / static_cast<double>(ps.faults)) : 0.0;
                ps.active = false;
                fnRem(vh);
            }
            g_pager = nullptr;
        }
        auto mem_peak = UwpGetMemoryStats();
        if (arena) VirtualFree(arena, 0, MEM_RELEASE);

        os << ",\"veh_pager\":{\"veh_source\":\"" << (fnAdd ? veh_src : "none") << "\""
           << ",\"virtual_gb\":" << virtual_gb
           << ",\"resident_window_mb\":4"
           << ",\"ok\":" << (pager_ok ? "true" : "false")
           << ",\"seh_exception\":\"" << HexU32(seh_exc) << "\""
           << ",\"faults_handled\":" << ps.faults
           << ",\"decommits\":" << ps.decommits
           << ",\"commit_failures\":" << ps.commit_failures
           << ",\"avg_fault_us\":" << avg_fault_us
           << ",\"before_mb\":" << ToMb(mem_before.usage_bytes)
           << ",\"peak_mb\":" << ToMb(mem_peak.usage_bytes) << "}";
    }

    os << "}";
    return os.str();
}

} // namespace xbprobe
