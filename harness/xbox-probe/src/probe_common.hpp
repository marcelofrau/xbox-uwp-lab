#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace xbprobe {

// Escapes a UTF-8 string for inclusion inside JSON double quotes.
std::string JsonEscape(const std::string& s);
std::string WideToUtf8(const std::wstring& w);
std::wstring Utf8ToWide(const std::string& s);
std::string HexU32(uint32_t v);
std::string HexU64(uint64_t v);

// Minimal JSON field extractors for flat request objects (zero external deps).
std::string JsonGetString(const std::string& body, const std::string& key, const std::string& def = "");
int64_t JsonGetInt(const std::string& body, const std::string& key, int64_t def = 0);
bool JsonGetBool(const std::string& body, const std::string& key, bool def = false);
std::vector<std::string> JsonGetStringArray(const std::string& body, const std::string& key);

// Structured ring-buffered logger (never calls OutputDebugString unless debugger attached).
void LogInfo(const std::string& tag, const std::string& msg);
void LogError(const std::string& tag, const std::string& msg);
void InitFileLogging(const std::string& local_folder);
void InstallCrashHandler();
std::string GetLogsJson(uint64_t since_seq);
uint64_t GetLatestLogSequence();
size_t GetLogLineCount();
std::vector<std::string> GetLogLines(size_t start, size_t max_lines);
std::vector<std::string> GetRecentLogLines(size_t max_lines);
uint64_t GetUptimeMs();
double QpcNowUs();

// Runs fn(ctx) inside an isolated SEH __try/__except block (no C++ unwinding clash).
// Returns true if fn returned normally, false if an OS exception occurred.
bool RunSehed(void (*fn)(void*), void* ctx, uint32_t* exception_code_out);

// Live benchmark panel drawn on the TV HUD (right side). Thread-safe; never call from a VEH.
struct HudBar { std::string label; double value = 0.0; /* 0..1 */ std::string text; };
struct HudPanel { bool active = false; std::string title; std::vector<std::string> lines; std::vector<HudBar> bars; };
void HudSet(const std::string& title, const std::vector<std::string>& lines, const std::vector<HudBar>& bars);
HudPanel HudGet();

// Synthetic benchmark datasets shared by memx/bench probes:
// zero|sparse|text|vertex|code|random|mixed.
void FillBenchDataset(const std::string& kind, std::vector<uint8_t>& buf);

// Probe route handlers (implemented in probe_*.cpp).
std::string HandleBench(const std::string& body);
std::string HandleSystemInfo();
std::string HandleMouseInfo(const std::string& body);
std::string HandleMemoryInfo();
std::string HandleMemoryLimit(const std::string& body);
std::string HandleMemorySweep(const std::string& body);
std::string HandleMemoryRecovery(const std::string& body);
std::string HandleMemoryAllocatorMatrix(const std::string& body);
std::string HandleDebuggerBoundary(const std::string& body);
std::string HandleSystemObservability();
std::string HandleMemoryApis();
std::string HandleMemoryCombined(const std::string& body);
std::string HandleMemoryCacheSize(const std::string& body);
std::string HandleMemoryDeep(const std::string& body);
std::string HandleMemoryPager(const std::string& body);
std::string HandleMemoryX(const std::string& body);
std::string HandlePackageManagerProbe();
std::string HandlePackageManagerOpsProbe();
std::string HandlePackageInstall(const std::string& body);
std::string HandlePackageRemove(const std::string& body);
std::string HandleNetworkAdapters();
std::string HandleNetworkLoopback();
std::string HandleNetworkConnect(const std::string& body);
std::string HandleApiProbe(const std::string& body);
std::string HandleD3D12Probe();
std::string HandleFfiCall(const std::string& body);
std::string HandleExecX64(const std::string& body);
std::string HandleModuleUpload(const std::string& query, const std::string& body);
std::string HandleModuleRun(const std::string& body);
std::string HandleModuleList();
std::string HandleModuleUnload(const std::string& body);

} // namespace xbprobe
