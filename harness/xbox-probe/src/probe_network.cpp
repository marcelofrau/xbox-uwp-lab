#include "probe_common.hpp"
#include "uwp_bridge.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <afunix.h>
#include <iphlpapi.h>
#include <fileapifromapp.h>

#include <cstring>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace xbprobe {

namespace {

struct NetCaseResult {
    std::string name;
    bool ok = false;
    int wsa_error = 0;
    DWORD last_error = 0;
    int32_t hresult = 0;
    double rtt_us = 0.0;
    std::string detail;
};

std::string FormatCase(const NetCaseResult& r) {
    std::ostringstream os;
    os << "{\"name\":\"" << JsonEscape(r.name) << "\""
       << ",\"ok\":" << (r.ok ? "true" : "false")
       << ",\"wsa_error\":" << r.wsa_error
       << ",\"last_error\":" << r.last_error
       << ",\"hresult\":\"" << HexU32(static_cast<uint32_t>(r.hresult)) << "\""
       << ",\"rtt_us\":" << r.rtt_us
       << ",\"detail\":\"" << JsonEscape(r.detail) << "\"}";
    return os.str();
}

NetCaseResult TestTcpSelf(const std::string& name, int family, const std::string& ip) {
    NetCaseResult r{};
    r.name = name;
    double t0 = QpcNowUs();

    SOCKET srv = socket(family, SOCK_STREAM, IPPROTO_TCP);
    if (srv == INVALID_SOCKET) {
        r.wsa_error = WSAGetLastError();
        r.detail = "server socket() failed";
        return r;
    }

    sockaddr_storage bind_addr{};
    int bind_len = 0;
    if (family == AF_INET) {
        auto* a = reinterpret_cast<sockaddr_in*>(&bind_addr);
        a->sin_family = AF_INET;
        a->sin_port = 0;
        inet_pton(AF_INET, ip.c_str(), &a->sin_addr);
        bind_len = sizeof(sockaddr_in);
    } else {
        auto* a = reinterpret_cast<sockaddr_in6*>(&bind_addr);
        a->sin6_family = AF_INET6;
        a->sin6_port = 0;
        inet_pton(AF_INET6, ip.c_str(), &a->sin6_addr);
        bind_len = sizeof(sockaddr_in6);
    }

    if (bind(srv, reinterpret_cast<sockaddr*>(&bind_addr), bind_len) == SOCKET_ERROR) {
        r.wsa_error = WSAGetLastError();
        r.detail = "bind(" + ip + ") failed";
        closesocket(srv);
        return r;
    }
    if (listen(srv, 1) == SOCKET_ERROR) {
        r.wsa_error = WSAGetLastError();
        r.detail = "listen() failed";
        closesocket(srv);
        return r;
    }

    sockaddr_storage actual{};
    int actual_len = sizeof(actual);
    getsockname(srv, reinterpret_cast<sockaddr*>(&actual), &actual_len);
    uint16_t port = (family == AF_INET)
        ? ntohs(reinterpret_cast<sockaddr_in*>(&actual)->sin_port)
        : ntohs(reinterpret_cast<sockaddr_in6*>(&actual)->sin6_port);

    DWORD to = 2000;
    setsockopt(srv, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&to), sizeof(to));

    int srv_err = 0;
    std::thread accept_thr([&]() {
        SOCKET peer = accept(srv, nullptr, nullptr);
        if (peer == INVALID_SOCKET) {
            srv_err = WSAGetLastError();
            return;
        }
        char buf[16] = {};
        int n = recv(peer, buf, sizeof(buf), 0);
        if (n > 0) send(peer, buf, n, 0);
        closesocket(peer);
    });

    SOCKET cli = socket(family, SOCK_STREAM, IPPROTO_TCP);
    if (cli == INVALID_SOCKET) {
        r.wsa_error = WSAGetLastError();
        r.detail = "client socket() failed";
        closesocket(srv);
        accept_thr.join();
        return r;
    }
    setsockopt(cli, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&to), sizeof(to));
    setsockopt(cli, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&to), sizeof(to));

    if (connect(cli, reinterpret_cast<sockaddr*>(&actual), actual_len) == SOCKET_ERROR) {
        r.wsa_error = WSAGetLastError();
        r.detail = "connect(" + ip + ":" + std::to_string(port) + ") failed";
        closesocket(cli);
        closesocket(srv);
        accept_thr.join();
        return r;
    }

    const char ping[] = "PING";
    send(cli, ping, 4, 0);
    char reply[16] = {};
    int n = recv(cli, reply, sizeof(reply), 0);
    r.rtt_us = QpcNowUs() - t0;
    r.ok = (n == 4 && std::memcmp(reply, "PING", 4) == 0);
    if (!r.ok) r.wsa_error = WSAGetLastError();
    r.detail = "ip=" + ip + " port=" + std::to_string(port) + " echo_bytes=" + std::to_string(n) +
               (srv_err ? (" srv_err=" + std::to_string(srv_err)) : "");

    closesocket(cli);
    closesocket(srv);
    accept_thr.join();
    return r;
}

NetCaseResult TestUdpSelf(const std::string& name, int family, const std::string& ip) {
    NetCaseResult r{};
    r.name = name;
    double t0 = QpcNowUs();

    SOCKET s1 = socket(family, SOCK_DGRAM, IPPROTO_UDP);
    SOCKET s2 = socket(family, SOCK_DGRAM, IPPROTO_UDP);
    if (s1 == INVALID_SOCKET || s2 == INVALID_SOCKET) {
        r.wsa_error = WSAGetLastError();
        r.detail = "socket() failed";
        if (s1 != INVALID_SOCKET) closesocket(s1);
        if (s2 != INVALID_SOCKET) closesocket(s2);
        return r;
    }

    sockaddr_storage bind_addr{};
    int bind_len = 0;
    if (family == AF_INET) {
        auto* a = reinterpret_cast<sockaddr_in*>(&bind_addr);
        a->sin_family = AF_INET;
        a->sin_port = 0;
        inet_pton(AF_INET, ip.c_str(), &a->sin_addr);
        bind_len = sizeof(sockaddr_in);
    } else {
        auto* a = reinterpret_cast<sockaddr_in6*>(&bind_addr);
        a->sin6_family = AF_INET6;
        a->sin6_port = 0;
        inet_pton(AF_INET6, ip.c_str(), &a->sin6_addr);
        bind_len = sizeof(sockaddr_in6);
    }

    if (bind(s1, reinterpret_cast<sockaddr*>(&bind_addr), bind_len) == SOCKET_ERROR) {
        r.wsa_error = WSAGetLastError();
        r.detail = "bind(" + ip + ") failed";
        closesocket(s1);
        closesocket(s2);
        return r;
    }

    sockaddr_storage actual{};
    int actual_len = sizeof(actual);
    getsockname(s1, reinterpret_cast<sockaddr*>(&actual), &actual_len);
    DWORD to = 1500;
    setsockopt(s1, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&to), sizeof(to));

    if (sendto(s2, "PING", 4, 0, reinterpret_cast<sockaddr*>(&actual), actual_len) == SOCKET_ERROR) {
        r.wsa_error = WSAGetLastError();
        r.detail = "sendto(" + ip + ") failed";
    } else {
        char buf[16] = {};
        int n = recvfrom(s1, buf, sizeof(buf), 0, nullptr, nullptr);
        r.rtt_us = QpcNowUs() - t0;
        r.ok = (n == 4 && std::memcmp(buf, "PING", 4) == 0);
        if (!r.ok) r.wsa_error = WSAGetLastError();
        r.detail = "ip=" + ip + " recv_bytes=" + std::to_string(n);
    }

    closesocket(s1);
    closesocket(s2);
    return r;
}

NetCaseResult TestAfUnix(const std::string& local_folder) {
    NetCaseResult r{};
    r.name = "af_unix_localfolder";
    double t0 = QpcNowUs();

    std::string sock_path = local_folder + "\\xbprobe.sock";
    DeleteFileFromAppW(Utf8ToWide(sock_path).c_str());

    SOCKET srv = socket(AF_UNIX, SOCK_STREAM, 0);
    if (srv == INVALID_SOCKET) {
        r.wsa_error = WSAGetLastError();
        r.detail = "socket(AF_UNIX) failed";
        return r;
    }

    SOCKADDR_UN addr{};
    addr.sun_family = AF_UNIX;
    if (sock_path.size() >= sizeof(addr.sun_path)) {
        r.detail = "path too long for sun_path: " + sock_path;
        closesocket(srv);
        return r;
    }
    std::memcpy(addr.sun_path, sock_path.c_str(), sock_path.size());

    if (bind(srv, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR) {
        r.wsa_error = WSAGetLastError();
        r.detail = "bind(" + sock_path + ") failed";
        closesocket(srv);
        return r;
    }
    if (listen(srv, 1) == SOCKET_ERROR) {
        r.wsa_error = WSAGetLastError();
        r.detail = "listen(AF_UNIX) failed";
        closesocket(srv);
        DeleteFileFromAppW(Utf8ToWide(sock_path).c_str());
        return r;
    }

    std::thread accept_thr([&]() {
        SOCKET p = accept(srv, nullptr, nullptr);
        if (p != INVALID_SOCKET) {
            char b[16] = {};
            int n = recv(p, b, sizeof(b), 0);
            if (n > 0) send(p, b, n, 0);
            closesocket(p);
        }
    });

    SOCKET cli = socket(AF_UNIX, SOCK_STREAM, 0);
    if (cli == INVALID_SOCKET) {
        r.wsa_error = WSAGetLastError();
        r.detail = "client socket(AF_UNIX) failed";
    } else if (connect(cli, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR) {
        r.wsa_error = WSAGetLastError();
        r.detail = "connect(AF_UNIX) failed";
    } else {
        send(cli, "UNIX", 4, 0);
        char reply[16] = {};
        int n = recv(cli, reply, sizeof(reply), 0);
        r.rtt_us = QpcNowUs() - t0;
        r.ok = (n == 4 && std::memcmp(reply, "UNIX", 4) == 0);
        if (!r.ok) r.wsa_error = WSAGetLastError();
        r.detail = "path=" + sock_path + " echo_bytes=" + std::to_string(n);
    }

    if (cli != INVALID_SOCKET) closesocket(cli);
    closesocket(srv);
    accept_thr.join();
    DeleteFileFromAppW(Utf8ToWide(sock_path).c_str());
    return r;
}

NetCaseResult TestLocalNamedPipe() {
    NetCaseResult r{};
    r.name = "named_pipe_local";
    double t0 = QpcNowUs();

    using FnCreateNamedPipeW = HANDLE(WINAPI*)(LPCWSTR, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, LPSECURITY_ATTRIBUTES);
    using FnConnectNamedPipe = BOOL(WINAPI*)(HANDLE, LPOVERLAPPED);

    HMODULE kb = GetModuleHandleW(L"kernelbase.dll");
    if (!kb) {
        r.detail = "kernelbase.dll handle unavailable";
        return r;
    }
    auto fnCreate = reinterpret_cast<FnCreateNamedPipeW>(GetProcAddress(kb, "CreateNamedPipeW"));
    auto fnConnect = reinterpret_cast<FnConnectNamedPipe>(GetProcAddress(kb, "ConnectNamedPipe"));
    if (!fnCreate || !fnConnect) {
        r.detail = "CreateNamedPipeW/ConnectNamedPipe not exported in kernelbase";
        return r;
    }

    const wchar_t* pipe_name = L"\\\\.\\pipe\\LOCAL\\xbprobe_ipc_test";
    HANDLE hp = fnCreate(pipe_name, PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE | PIPE_WAIT, 1, 1024, 1024, 1000, nullptr);
    if (hp == INVALID_HANDLE_VALUE) {
        r.last_error = GetLastError();
        r.detail = "CreateNamedPipeW(\\\\.\\pipe\\LOCAL\\...) failed";
        return r;
    }

    std::thread srv_thr([&]() {
        if (fnConnect(hp, nullptr) || GetLastError() == ERROR_PIPE_CONNECTED) {
            char b[16] = {};
            DWORD rd = 0, wr = 0;
            if (ReadFile(hp, b, 4, &rd, nullptr) && rd == 4) {
                WriteFile(hp, b, 4, &wr, nullptr);
            }
        }
    });

    HANDLE hc = CreateFile2FromAppW(pipe_name, GENERIC_READ | GENERIC_WRITE, 0, OPEN_EXISTING, nullptr);
    if (hc == INVALID_HANDLE_VALUE) {
        r.last_error = GetLastError();
        r.detail = "CreateFile2FromAppW(pipe) failed";
        CancelIoEx(hp, nullptr);
        CloseHandle(hp);
        srv_thr.join();
        return r;
    }

    DWORD wr = 0, rd = 0;
    char reply[16] = {};
    WriteFile(hc, "PIPE", 4, &wr, nullptr);
    ReadFile(hc, reply, 4, &rd, nullptr);
    r.rtt_us = QpcNowUs() - t0;
    r.ok = (rd == 4 && std::memcmp(reply, "PIPE", 4) == 0);
    r.detail = "echo_bytes=" + std::to_string(rd);

    CloseHandle(hc);
    CloseHandle(hp);
    srv_thr.join();
    return r;
}

std::string FindFirstLanIpv4() {
    auto hosts = UwpGetHostNames();
    for (const auto& h : hosts) {
        if (h.type == 1 && h.canonical_name != "127.0.0.1" && h.canonical_name.rfind("169.254.", 0) != 0) {
            return h.canonical_name;
        }
    }
    return {};
}

} // namespace

std::string HandleNetworkAdapters() {
    auto hosts = UwpGetHostNames();
    std::ostringstream os;
    os << "{\"ok\":true,\"winrt_hostnames\":[";
    for (size_t i = 0; i < hosts.size(); ++i) {
        if (i > 0) os << ',';
        os << "{\"canonical\":\"" << JsonEscape(hosts[i].canonical_name) << "\""
           << ",\"display\":\"" << JsonEscape(hosts[i].display_name) << "\""
           << ",\"type\":" << hosts[i].type << "}";
    }
    os << "],\"adapters\":[";

    ULONG buf_sz = 32 * 1024;
    std::vector<uint8_t> buf(buf_sz);
    auto* addrs = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data());
    ULONG rc = GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_INCLUDE_PREFIX, nullptr, addrs, &buf_sz);
    if (rc == ERROR_BUFFER_OVERFLOW) {
        buf.resize(buf_sz);
        addrs = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data());
        rc = GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_INCLUDE_PREFIX, nullptr, addrs, &buf_sz);
    }

    if (rc == NO_ERROR) {
        bool first_a = true;
        for (auto* a = addrs; a != nullptr; a = a->Next) {
            if (!first_a) os << ',';
            first_a = false;
            os << "{\"name\":\"" << JsonEscape(a->AdapterName ? a->AdapterName : "") << "\""
               << ",\"friendly\":\"" << JsonEscape(a->FriendlyName ? WideToUtf8(a->FriendlyName) : "") << "\""
               << ",\"if_type\":" << a->IfType
               << ",\"oper_status\":" << static_cast<int>(a->OperStatus)
               << ",\"unicast\":[";
            bool first_u = true;
            for (auto* u = a->FirstUnicastAddress; u != nullptr; u = u->Next) {
                char ipbuf[INET6_ADDRSTRLEN] = {};
                auto* sa = u->Address.lpSockaddr;
                if (sa->sa_family == AF_INET) {
                    inet_ntop(AF_INET, &reinterpret_cast<sockaddr_in*>(sa)->sin_addr, ipbuf, sizeof(ipbuf));
                } else if (sa->sa_family == AF_INET6) {
                    inet_ntop(AF_INET6, &reinterpret_cast<sockaddr_in6*>(sa)->sin6_addr, ipbuf, sizeof(ipbuf));
                } else {
                    continue;
                }
                if (!first_u) os << ',';
                first_u = false;
                os << "\"" << JsonEscape(ipbuf) << "\"";
            }
            os << "]}";
        }
    }
    os << "],\"get_adapters_rc\":" << rc << "}";
    return os.str();
}

std::string HandleNetworkLoopback() {
    auto paths = UwpGetPaths();
    std::string lan_ip = FindFirstLanIpv4();

    std::vector<NetCaseResult> results;
    results.push_back(TestTcpSelf("winsock_tcp_127_0_0_1", AF_INET, "127.0.0.1"));
    results.push_back(TestTcpSelf("winsock_tcp_ipv6_loopback", AF_INET6, "::1"));
    results.push_back(TestUdpSelf("winsock_udp_127_0_0_1", AF_INET, "127.0.0.1"));
    results.push_back(TestUdpSelf("winsock_udp_ipv6_loopback", AF_INET6, "::1"));

    if (!lan_ip.empty()) {
        results.push_back(TestTcpSelf("winsock_tcp_own_lan_ip", AF_INET, lan_ip));
        results.push_back(TestUdpSelf("winsock_udp_own_lan_ip", AF_INET, lan_ip));
    }

    results.push_back(TestAfUnix(paths.local_folder));
    results.push_back(TestLocalNamedPipe());

    // WinRT StreamSocketListener + StreamSocket matrix
    auto run_winrt = [&](const std::string& label, const std::string& host) {
        auto wr = UwpTestWinRtStreamSocket(host);
        NetCaseResult r{};
        r.name = label;
        r.ok = wr.ok;
        r.hresult = wr.hresult;
        r.rtt_us = wr.rtt_us;
        r.detail = "host=" + host + " " + wr.detail;
        results.push_back(std::move(r));
    };
    run_winrt("winrt_streamsocket_127_0_0_1", "127.0.0.1");
    run_winrt("winrt_streamsocket_localhost", "localhost");
    if (!lan_ip.empty()) {
        run_winrt("winrt_streamsocket_own_lan_ip", lan_ip);
    }

    std::ostringstream os;
    os << "{\"ok\":true,\"detected_lan_ip\":\"" << JsonEscape(lan_ip) << "\",\"cases\":[";
    for (size_t i = 0; i < results.size(); ++i) {
        if (i > 0) os << ',';
        os << FormatCase(results[i]);
    }
    os << "]}";
    return os.str();
}

std::string HandleNetworkConnect(const std::string& body) {
    std::string host = JsonGetString(body, "host", "127.0.0.1");
    int64_t port = JsonGetInt(body, "port", 11443);
    std::string proto = JsonGetString(body, "proto", "tcp");
    int64_t timeout_ms = JsonGetInt(body, "timeout_ms", 2000);
    if (timeout_ms < 100) timeout_ms = 100;
    if (timeout_ms > 15000) timeout_ms = 15000;

    double t0 = QpcNowUs();
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = (proto == "udp") ? SOCK_DGRAM : SOCK_STREAM;
    hints.ai_protocol = (proto == "udp") ? IPPROTO_UDP : IPPROTO_TCP;

    addrinfo* res = nullptr;
    std::string port_str = std::to_string(port);
    int gai_rc = getaddrinfo(host.c_str(), port_str.c_str(), &hints, &res);
    if (gai_rc != 0 || !res) {
        return "{\"ok\":false,\"stage\":\"getaddrinfo\",\"host\":\"" + JsonEscape(host) +
               "\",\"port\":" + port_str + ",\"wsa_error\":" + std::to_string(gai_rc) + "}";
    }

    SOCKET s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (s == INVALID_SOCKET) {
        int err = WSAGetLastError();
        freeaddrinfo(res);
        return "{\"ok\":false,\"stage\":\"socket\",\"wsa_error\":" + std::to_string(err) + "}";
    }

    // Non-blocking connect with select() timeout so blocked ports return quickly.
    u_long nb = 1;
    ioctlsocket(s, FIONBIO, &nb);
    int rc = connect(s, res->ai_addr, static_cast<int>(res->ai_addrlen));
    int wsa_err = 0;
    bool connected = (rc == 0);
    if (!connected) {
        wsa_err = WSAGetLastError();
        if (wsa_err == WSAEWOULDBLOCK) {
            fd_set wfds, efds;
            FD_ZERO(&wfds);
            FD_ZERO(&efds);
            FD_SET(s, &wfds);
            FD_SET(s, &efds);
            timeval tv{};
            tv.tv_sec = static_cast<long>(timeout_ms / 1000);
            tv.tv_usec = static_cast<long>((timeout_ms % 1000) * 1000);
            int sel = select(0, nullptr, &wfds, &efds, &tv);
            if (sel > 0 && FD_ISSET(s, &wfds)) {
                int so_err = 0;
                int optlen = sizeof(so_err);
                getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&so_err), &optlen);
                connected = (so_err == 0);
                wsa_err = so_err;
            } else if (sel == 0) {
                wsa_err = WSAETIMEDOUT;
            } else {
                int so_err = 0;
                int optlen = sizeof(so_err);
                getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&so_err), &optlen);
                wsa_err = so_err ? so_err : WSAGetLastError();
            }
        }
    }

    double rtt_us = QpcNowUs() - t0;
    closesocket(s);
    freeaddrinfo(res);

    std::ostringstream os;
    os << "{\"ok\":" << (connected ? "true" : "false")
       << ",\"host\":\"" << JsonEscape(host) << "\""
       << ",\"port\":" << port
       << ",\"proto\":\"" << JsonEscape(proto) << "\""
       << ",\"wsa_error\":" << wsa_err
       << ",\"rtt_us\":" << rtt_us << "}";
    return os.str();
}

} // namespace xbprobe
