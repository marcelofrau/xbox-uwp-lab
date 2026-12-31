#include "http_server.hpp"
#include "probe_common.hpp"
#include "uwp_bridge.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <sstream>
#include <string>

namespace xbprobe {

namespace {

std::string ToLowerAscii(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool SendAll(SOCKET s, const char* data, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        int n = send(s, data + sent, static_cast<int>(len - sent), 0);
        if (n <= 0) return false;
        sent += static_cast<size_t>(n);
    }
    return true;
}

void SendJson(SOCKET s, int status, const char* status_text, const std::string& json) {
    std::ostringstream hdr;
    hdr << "HTTP/1.1 " << status << " " << status_text << "\r\n"
        << "Content-Type: application/json; charset=utf-8\r\n"
        << "Content-Length: " << json.size() << "\r\n"
        << "Connection: close\r\n"
        << "Access-Control-Allow-Origin: *\r\n\r\n";
    std::string h = hdr.str();
    SendAll(s, h.data(), h.size());
    SendAll(s, json.data(), json.size());
}

std::string BuildHealthJson(uint16_t port) {
    auto mem = UwpGetMemoryStats();
    auto paths = UwpGetPaths();
    auto hosts = UwpGetHostNames();

    std::ostringstream os;
    os << "{\"ok\":true"
       << ",\"app\":\"xbox-probe\""
       << ",\"version\":\"" << JsonEscape(paths.package_version) << "\""
       << ",\"pfn\":\"" << JsonEscape(paths.package_family_name) << "\""
       << ",\"port\":" << port
       << ",\"uptime_ms\":" << GetUptimeMs()
       << ",\"debugger\":" << (IsDebuggerPresent() ? "true" : "false")
       << ",\"memory\":{\"usage_bytes\":" << mem.usage_bytes
       << ",\"usage_mb\":" << (mem.usage_bytes / (1024.0 * 1024.0))
       << ",\"limit_bytes\":" << mem.limit_bytes
       << ",\"limit_mb\":" << (mem.limit_bytes / (1024.0 * 1024.0))
       << ",\"expected_limit_mb\":" << (mem.expected_limit_bytes / (1024.0 * 1024.0))
       << ",\"has_expanded_resources\":" << (mem.has_expanded_resources ? "true" : "false")
       << ",\"has_expanded_resources_hr\":\"" << HexU32(static_cast<uint32_t>(mem.has_expanded_resources_hr)) << "\""
       << ",\"level\":" << mem.usage_level << "}"
       << ",\"ips\":[";
    bool first = true;
    for (const auto& h : hosts) {
        if (h.type == 1 || h.type == 2) {
            if (!first) os << ',';
            first = false;
            os << "\"" << JsonEscape(h.canonical_name) << "\"";
        }
    }
    os << "]}";
    return os.str();
}

} // namespace

HttpProbeServer::~HttpProbeServer() { Stop(); }

bool HttpProbeServer::Start(uint16_t port) {
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        LogError("http", "WSAStartup failed");
        return false;
    }

    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) {
        LogError("http", "socket() failed wsa=" + std::to_string(WSAGetLastError()));
        return false;
    }

    int opt = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&opt), sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port);

    if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR) {
        LogError("http", "bind(:" + std::to_string(port) + ") failed wsa=" + std::to_string(WSAGetLastError()));
        closesocket(s);
        return false;
    }
    if (listen(s, 8) == SOCKET_ERROR) {
        LogError("http", "listen() failed wsa=" + std::to_string(WSAGetLastError()));
        closesocket(s);
        return false;
    }

    port_ = port;
    listen_sock_ = static_cast<uintptr_t>(s);
    running_.store(true);
    LogInfo("http", "Listening on 0.0.0.0:" + std::to_string(port_));
    thread_ = std::thread(&HttpProbeServer::ServerLoop, this);
    return true;
}

void HttpProbeServer::Stop() {
    if (!running_.exchange(false)) return;
    if (listen_sock_ != ~static_cast<uintptr_t>(0)) {
        closesocket(static_cast<SOCKET>(listen_sock_));
        listen_sock_ = ~static_cast<uintptr_t>(0);
    }
    if (thread_.joinable()) thread_.join();
}

void HttpProbeServer::ServerLoop() {
    SOCKET ls = static_cast<SOCKET>(listen_sock_);
    while (running_.load()) {
        sockaddr_in client_addr{};
        int len = sizeof(client_addr);
        SOCKET c = accept(ls, reinterpret_cast<sockaddr*>(&client_addr), &len);
        if (c == INVALID_SOCKET) {
            if (!running_.load()) break;
            continue;
        }
        HandleClient(static_cast<uintptr_t>(c));
        closesocket(c);
    }
}

void HttpProbeServer::HandleClient(uintptr_t client_sock) {
    SOCKET c = static_cast<SOCKET>(client_sock);
    DWORD timeout_ms = 30000;
    setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout_ms), sizeof(timeout_ms));
    setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeout_ms), sizeof(timeout_ms));

    std::string raw;
    raw.reserve(4096);
    char buf[16384];
    size_t hdr_end = std::string::npos;
    size_t content_len = 0;
    constexpr size_t kMaxHttpRequestBytes = 16 * 1024 * 1024;

    while (raw.size() < kMaxHttpRequestBytes) {
        int n = recv(c, buf, sizeof(buf), 0);
        if (n <= 0) break;
        raw.append(buf, static_cast<size_t>(n));
        if (hdr_end == std::string::npos) {
            hdr_end = raw.find("\r\n\r\n");
            if (hdr_end != std::string::npos) {
                std::string hdrs_low = ToLowerAscii(raw.substr(0, hdr_end));
                size_t cl = hdrs_low.find("content-length:");
                if (cl != std::string::npos) {
                    content_len = static_cast<size_t>(std::strtoull(hdrs_low.c_str() + cl + 15, nullptr, 10));
                    if (hdr_end + 4 + content_len <= kMaxHttpRequestBytes) {
                        raw.reserve(hdr_end + 4 + content_len);
                    }
                }
            }
        }
        if (hdr_end != std::string::npos && raw.size() >= hdr_end + 4 + content_len) {
            break;
        }
    }

    if (hdr_end == std::string::npos) {
        SendJson(c, 400, "Bad Request", "{\"error\":\"malformed_http\"}");
        return;
    }

    std::string header_block = raw.substr(0, hdr_end);
    std::string body = raw.substr(hdr_end + 4, content_len);

    size_t line_end = header_block.find("\r\n");
    std::string req_line = header_block.substr(0, line_end);
    std::istringstream rl(req_line);
    std::string method, target;
    rl >> method >> target;

    std::string path = target;
    std::string query;
    size_t qpos = target.find('?');
    if (qpos != std::string::npos) {
        path = target.substr(0, qpos);
        query = target.substr(qpos + 1);
    }

    bool has_control = false;
    {
        std::string low = ToLowerAscii(header_block);
        size_t pos = low.find("x-probe-control:");
        if (pos != std::string::npos) {
            size_t v = low.find_first_not_of(" \t", pos + 16);
            if (v != std::string::npos && low[v] == '1') has_control = true;
        }
    }

    UwpNotifyProbeActivity();
    LogInfo("http", method + " " + target);

    if (method == "POST" && !has_control) {
        SendJson(c, 403, "Forbidden", "{\"error\":\"missing_header_X-Probe-Control_1\"}");
        return;
    }

    struct RouteCtx {
        std::string path;
        std::string query;
        std::string body;
        uint16_t port;
        std::string response;
        int status = 200;
    } rctx{path, query, body, port_, {}, 200};

    auto dispatch = [](void* p) {
        auto* ctx = static_cast<RouteCtx*>(p);
        if (ctx->path == "/api/health" || ctx->path == "/") {
            ctx->response = BuildHealthJson(ctx->port);
        } else if (ctx->path == "/api/system") {
            ctx->response = HandleSystemInfo();
        } else if (ctx->path == "/api/probe/lifecycle") {
            ctx->response = UwpGetLifecycleJson(ctx->body);
        } else if (ctx->path == "/api/probe/helper/launch") {
            ctx->response = UwpLaunchHelperProbe(ctx->body);
        } else if (ctx->path == "/api/probe/oop-background") {
            ctx->response = UwpRunOopBackgroundProbe(ctx->body);
        } else if (ctx->path == "/api/probe/input/mouse") {
            ctx->response = HandleMouseInfo(ctx->body);
        } else if (ctx->path == "/api/logs") {
            uint64_t since = 0;
            size_t sp = ctx->query.find("since=");
            if (sp != std::string::npos) since = std::strtoull(ctx->query.c_str() + sp + 6, nullptr, 10);
            ctx->response = GetLogsJson(since);
        } else if (ctx->path == "/api/probe/memory/info") {
            ctx->response = HandleMemoryInfo();
        } else if (ctx->path == "/api/probe/memory/limit") {
            ctx->response = HandleMemoryLimit(ctx->body);
        } else if (ctx->path == "/api/probe/memory/sweep") {
            ctx->response = HandleMemorySweep(ctx->body);
        } else if (ctx->path == "/api/probe/memory/recovery") {
            ctx->response = HandleMemoryRecovery(ctx->body);
        } else if (ctx->path == "/api/probe/memory/allocator-matrix") {
            ctx->response = HandleMemoryAllocatorMatrix(ctx->body);
        } else if (ctx->path == "/api/probe/debugger-boundary") {
            ctx->response = HandleDebuggerBoundary(ctx->body);
        } else if (ctx->path == "/api/probe/system-observability") {
            ctx->response = HandleSystemObservability();
        } else if (ctx->path == "/api/probe/memory/apis") {
            ctx->response = HandleMemoryApis();
        } else if (ctx->path == "/api/probe/memory/combined") {
            ctx->response = HandleMemoryCombined(ctx->body);
        } else if (ctx->path == "/api/probe/memory/cachesize") {
            ctx->response = HandleMemoryCacheSize(ctx->body);
        } else if (ctx->path == "/api/probe/memory/deep") {
            ctx->response = HandleMemoryDeep(ctx->body);
        } else if (ctx->path == "/api/probe/memory/pager") {
            ctx->response = HandleMemoryPager(ctx->body);
        } else if (ctx->path == "/api/probe/bench") {
            ctx->response = HandleBench(ctx->body);
        } else if (ctx->path == "/api/probe/memory/x") {
            ctx->response = HandleMemoryX(ctx->body);
        } else if (ctx->path == "/api/probe/packagemanager") {
            ctx->response = HandlePackageManagerProbe();
        } else if (ctx->path == "/api/probe/packagemanager/ops") {
            ctx->response = HandlePackageManagerOpsProbe();
        } else if (ctx->path == "/api/probe/packagemanager/install") {
            ctx->response = HandlePackageInstall(ctx->body);
        } else if (ctx->path == "/api/probe/packagemanager/remove") {
            ctx->response = HandlePackageRemove(ctx->body);
        } else if (ctx->path == "/api/probe/network/adapters") {
            ctx->response = HandleNetworkAdapters();
        } else if (ctx->path == "/api/probe/network/loopback") {
            ctx->response = HandleNetworkLoopback();
        } else if (ctx->path == "/api/probe/network/connect") {
            ctx->response = HandleNetworkConnect(ctx->body);
        } else if (ctx->path == "/api/probe/api") {
            ctx->response = HandleApiProbe(ctx->body);
        } else if (ctx->path == "/api/probe/d3d12") {
            ctx->response = HandleD3D12Probe();
        } else if (ctx->path == "/api/probe/call") {
            ctx->response = HandleFfiCall(ctx->body);
        } else if (ctx->path == "/api/probe/exec_x64") {
            ctx->response = HandleExecX64(ctx->body);
        } else if (ctx->path == "/api/probe/module/upload") {
            ctx->response = HandleModuleUpload(ctx->query, ctx->body);
        } else if (ctx->path == "/api/probe/module/run") {
            ctx->response = HandleModuleRun(ctx->body);
        } else if (ctx->path == "/api/probe/module/list") {
            ctx->response = HandleModuleList();
        } else if (ctx->path == "/api/probe/module/unload") {
            ctx->response = HandleModuleUnload(ctx->body);
        } else {
            ctx->status = 404;
            ctx->response = "{\"error\":\"not_found\",\"path\":\"" + JsonEscape(ctx->path) + "\"}";
        }
    };

    uint32_t exc = 0;
    if (!RunSehed(dispatch, &rctx, &exc)) {
        LogError("http", "SEH exception " + HexU32(exc) + " on " + path);
        SendJson(c, 500, "Internal Server Error",
                 "{\"ok\":false,\"seh_exception\":\"" + HexU32(exc) + "\",\"path\":\"" + JsonEscape(path) + "\"}");
        return;
    }

    SendJson(c, rctx.status, rctx.status == 200 ? "OK" : "Not Found", rctx.response);
}

} // namespace xbprobe
