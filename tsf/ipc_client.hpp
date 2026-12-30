#pragma once

#include "protocol/ipc_protocol.hpp"

namespace liuguang::tsf {

// Ultra-lightweight fail-safe Named Pipe client.
// Returns false immediately if liuguang_server.exe is offline so typing never blocks.
class IpcClient {
public:
    static bool Send(const ipc::PipeRequest& req, ipc::PipeResponse& resp, DWORD timeout_ms = 30);
};

} // namespace liuguang::tsf
