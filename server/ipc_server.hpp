#pragma once

#include "protocol/ipc_protocol.hpp"
#include <atomic>
#include <functional>
#include <thread>

namespace liuguang::server {

class IpcServer {
public:
    using HandlerFn = std::function<ipc::PipeResponse(const ipc::PipeRequest&)>;

    IpcServer() = default;
    ~IpcServer();

    bool Start(HandlerFn handler);
    void Stop();

private:
    void ServerLoop();

    HandlerFn         handler_;
    std::atomic<bool> running_{false};
    std::thread       thread_;
};

} // namespace liuguang::server
