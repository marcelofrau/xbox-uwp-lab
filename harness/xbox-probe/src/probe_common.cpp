#include "probe_common.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <fileapifromapp.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <sstream>

namespace xbprobe {

namespace {

struct LogEntry {
    uint64_t seq = 0;
    uint64_t t_ms = 0;
    std::string level;
    std::string tag;
    std::string msg;
};

constexpr size_t kMaxLogs = 1024;
std::mutex g_log_mu;
std::deque<LogEntry> g_logs;
std::atomic<uint64_t> g_log_seq{0};
HANDLE g_log_file = INVALID_HANDLE_VALUE;
uint64_t g_start_ms = GetTickCount64();

double g_qpc_inv_us = []() {
    LARGE_INTEGER f{};
    QueryPerformanceFrequency(&f);
    return f.QuadPart > 0 ? (1000000.0 / static_cast<double>(f.QuadPart)) : 0.0;
}();

LONG WINAPI CrashFilter(EXCEPTION_POINTERS* ep) {
    if (g_log_file != INVALID_HANDLE_VALUE && ep && ep->ExceptionRecord) {
        char buf[256];
        int n = std::snprintf(
            buf, sizeof(buf),
            "[CRASH] code=0x%08lX addr=0x%p\r\n",
            static_cast<unsigned long>(ep->ExceptionRecord->ExceptionCode),
            ep->ExceptionRecord->ExceptionAddress);
        if (n > 0) {
            DWORD written = 0;
            WriteFile(g_log_file, buf, static_cast<DWORD>(n), &written, nullptr);
            FlushFileBuffers(g_log_file);
        }
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

void AppendLog(const char* level, const std::string& tag, const std::string& msg) {
    const uint64_t seq = ++g_log_seq;
    const uint64_t t_ms = GetTickCount64() - g_start_ms;
    std::string line = "[" + std::to_string(t_ms) + "ms][" + level + "][" + tag + "] " + msg + "\r\n";

    {
        std::lock_guard<std::mutex> lock(g_log_mu);
        if (g_logs.size() >= kMaxLogs) g_logs.pop_front();
        g_logs.push_back(LogEntry{seq, t_ms, level, tag, msg});
        if (g_log_file != INVALID_HANDLE_VALUE) {
            DWORD written = 0;
            WriteFile(g_log_file, line.data(), static_cast<DWORD>(line.size()), &written, nullptr);
        }
    }
    // Never call OutputDebugString unconditionally on retail Xbox (tile-launch kill rule).
    if (IsDebuggerPresent()) {
        OutputDebugStringA(line.c_str());
    }
}

size_t FindJsonKeyPos(const std::string& body, const std::string& key) {
    std::string needle = "\"" + key + "\"";
    size_t pos = body.find(needle);
    while (pos != std::string::npos) {
        size_t colon = body.find_first_not_of(" \t\r\n", pos + needle.size());
        if (colon != std::string::npos && body[colon] == ':') {
            return body.find_first_not_of(" \t\r\n", colon + 1);
        }
        pos = body.find(needle, pos + needle.size());
    }
    return std::string::npos;
}

} // namespace

std::string JsonEscape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
        }
    }
    return out;
}

std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (len <= 0) return {};
    std::string out(static_cast<size_t>(len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), len, nullptr, nullptr);
    return out;
}

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (len <= 0) return {};
    std::wstring out(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), len);
    return out;
}

std::string HexU32(uint32_t v) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "0x%08X", v);
    return buf;
}

std::string HexU64(uint64_t v) {
    char buf[24];
    std::snprintf(buf, sizeof(buf), "0x%016llX", static_cast<unsigned long long>(v));
    return buf;
}

std::string JsonGetString(const std::string& body, const std::string& key, const std::string& def) {
    size_t pos = FindJsonKeyPos(body, key);
    if (pos == std::string::npos || pos >= body.size() || body[pos] != '"') return def;
    ++pos;
    std::string out;
    while (pos < body.size()) {
        char c = body[pos++];
        if (c == '"') return out;
        if (c == '\\' && pos < body.size()) {
            char esc = body[pos++];
            switch (esc) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                default: out.push_back(esc); break;
            }
        } else {
            out.push_back(c);
        }
    }
    return def;
}

int64_t JsonGetInt(const std::string& body, const std::string& key, int64_t def) {
    size_t pos = FindJsonKeyPos(body, key);
    if (pos == std::string::npos || pos >= body.size()) return def;
    char* end = nullptr;
    long long val = std::strtoll(body.c_str() + pos, &end, 0);
    if (end == body.c_str() + pos) return def;
    return static_cast<int64_t>(val);
}

bool JsonGetBool(const std::string& body, const std::string& key, bool def) {
    size_t pos = FindJsonKeyPos(body, key);
    if (pos == std::string::npos || pos >= body.size()) return def;
    if (body.compare(pos, 4, "true") == 0) return true;
    if (body.compare(pos, 5, "false") == 0) return false;
    return def;
}

std::vector<std::string> JsonGetStringArray(const std::string& body, const std::string& key) {
    std::vector<std::string> out;
    size_t pos = FindJsonKeyPos(body, key);
    if (pos == std::string::npos || pos >= body.size() || body[pos] != '[') return out;
    ++pos;
    while (pos < body.size()) {
        pos = body.find_first_not_of(" \t\r\n,", pos);
        if (pos == std::string::npos || body[pos] == ']') break;
        if (body[pos] != '"') break;
        ++pos;
        std::string item;
        while (pos < body.size()) {
            char c = body[pos++];
            if (c == '"') break;
            if (c == '\\' && pos < body.size()) item.push_back(body[pos++]);
            else item.push_back(c);
        }
        out.push_back(std::move(item));
    }
    return out;
}

void LogInfo(const std::string& tag, const std::string& msg) { AppendLog("INFO", tag, msg); }
void LogError(const std::string& tag, const std::string& msg) { AppendLog("ERR", tag, msg); }

void InitFileLogging(const std::string& local_folder) {
    if (local_folder.empty()) return;
    std::wstring path = Utf8ToWide(local_folder + "\\xbox-probe.log");
    HANDLE h = CreateFile2FromAppW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, CREATE_ALWAYS, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        std::lock_guard<std::mutex> lock(g_log_mu);
        g_log_file = h;
    }
}

void InstallCrashHandler() {
    SetUnhandledExceptionFilter(CrashFilter);
}

std::string GetLogsJson(uint64_t since_seq) {
    std::lock_guard<std::mutex> lock(g_log_mu);
    std::ostringstream os;
    os << "{\"latest_seq\":" << g_log_seq.load() << ",\"entries\":[";
    bool first = true;
    for (const auto& e : g_logs) {
        if (e.seq <= since_seq) continue;
        if (!first) os << ',';
        first = false;
        os << "{\"seq\":" << e.seq
           << ",\"t_ms\":" << e.t_ms
           << ",\"level\":\"" << JsonEscape(e.level) << "\""
           << ",\"tag\":\"" << JsonEscape(e.tag) << "\""
           << ",\"msg\":\"" << JsonEscape(e.msg) << "\"}";
    }
    os << "]}";
    return os.str();
}

uint64_t GetLatestLogSequence() {
    return g_log_seq.load();
}

size_t GetLogLineCount() {
    std::lock_guard<std::mutex> lock(g_log_mu);
    return g_logs.size();
}

std::vector<std::string> GetLogLines(size_t start, size_t max_lines) {
    std::lock_guard<std::mutex> lock(g_log_mu);
    std::vector<std::string> out;
    if (start >= g_logs.size() || max_lines == 0) return out;

    const size_t count = (std::min)(max_lines, g_logs.size() - start);
    out.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        const auto& e = g_logs[start + i];
        out.push_back("[" + std::to_string(e.t_ms) + "ms][" + e.level + "][" + e.tag + "] " + e.msg);
    }
    return out;
}

std::vector<std::string> GetRecentLogLines(size_t max_lines) {
    const size_t count = GetLogLineCount();
    const size_t start = (count > max_lines) ? (count - max_lines) : 0;
    return GetLogLines(start, max_lines);
}

uint64_t GetUptimeMs() { return GetTickCount64() - g_start_ms; }

double QpcNowUs() {
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    return static_cast<double>(now.QuadPart) * g_qpc_inv_us;
}

// Pure-SEH wrapper function: zero C++ objects with destructors in scope (avoids C2712).
bool RunSehed(void (*fn)(void*), void* ctx, uint32_t* exception_code_out) {
    uint32_t code = 0;
    __try {
        fn(ctx);
        if (exception_code_out) *exception_code_out = 0;
        return true;
    } __except (code = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
        if (exception_code_out) *exception_code_out = code;
        return false;
    }
}

namespace {
std::mutex g_hud_mu;
HudPanel g_hud;
} // namespace

void HudSet(const std::string& title, const std::vector<std::string>& lines, const std::vector<HudBar>& bars) {
    std::lock_guard<std::mutex> lk(g_hud_mu);
    g_hud.active = true;
    g_hud.title = title;
    g_hud.lines = lines;
    g_hud.bars = bars;
}

HudPanel HudGet() {
    std::lock_guard<std::mutex> lk(g_hud_mu);
    return g_hud;
}

} // namespace xbprobe
