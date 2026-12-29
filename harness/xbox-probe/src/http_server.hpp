#pragma once

#include <atomic>
#include <cstdint>
#include <thread>

namespace xbprobe {

class HttpProbeServer {
public:
    HttpProbeServer() = default;
    ~HttpProbeServer();

    bool Start(uint16_t port = 8765);
    void Stop();
    uint16_t Port() const { return port_; }
    bool IsRunning() const { return running_.load(); }

private:
    void ServerLoop();
    void HandleClient(uintptr_t client_sock);

    std::atomic<bool> running_{false};
    uintptr_t listen_sock_ = ~static_cast<uintptr_t>(0);
    uint16_t port_ = 8765;
    std::thread thread_;
};

} // namespace xbprobe
