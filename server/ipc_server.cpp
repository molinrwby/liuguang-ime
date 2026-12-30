#include "server/ipc_server.hpp"

#include <sddl.h>

namespace liuguang::server {

IpcServer::~IpcServer() {
    Stop();
}

bool IpcServer::Start(HandlerFn handler) {
    if (running_.load()) return true;
    handler_ = std::move(handler);
    running_.store(true);
    thread_ = std::thread(&IpcServer::ServerLoop, this);
    return true;
}

void IpcServer::Stop() {
    if (!running_.exchange(false)) return;

    // Wake up ConnectNamedPipe cleanly by opening a dummy connection
    HANDLE wake = CreateFileW(
        ipc::kPipeName,
        GENERIC_READ | GENERIC_WRITE,
        0, nullptr, OPEN_EXISTING, 0, nullptr
    );
    if (wake != INVALID_HANDLE_VALUE) {
        CloseHandle(wake);
    }

    if (thread_.joinable()) {
        thread_.join();
    }
}

void IpcServer::ServerLoop() {
    // Allow Authenticated Users (AU) and ALL APPLICATION PACKAGES (AC) so Notepad/Edge/UWP can connect.
    PSECURITY_DESCRIPTOR sd = nullptr;
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = FALSE;

    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:(A;;GA;;;AU)(A;;GA;;;AC)S:(ML;;NW;;;LW)", SDDL_REVISION_1, &sd, nullptr)) {
        sa.lpSecurityDescriptor = sd;
    }

    while (running_.load()) {
        HANDLE pipe = CreateNamedPipeW(
            ipc::kPipeName,
            PIPE_ACCESS_DUPLEX,
            PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
            PIPE_UNLIMITED_INSTANCES,
            8192,
            8192,
            50,
            sd ? &sa : nullptr
        );
        if (pipe == INVALID_HANDLE_VALUE) {
            Sleep(50);
            continue;
        }

        const BOOL connected = ConnectNamedPipe(pipe, nullptr) ? TRUE : (GetLastError() == ERROR_PIPE_CONNECTED);
        if (!running_.load()) {
            CloseHandle(pipe);
            break;
        }

        if (connected) {
            ipc::PipeRequest req{};
            if (ipc::ReadRequest(pipe, req)) {
                ipc::PipeResponse resp{};
                if (handler_) {
                    resp = handler_(req);
                }
                ipc::WriteResponse(pipe, resp);
                FlushFileBuffers(pipe);
            }
            DisconnectNamedPipe(pipe);
        }
        CloseHandle(pipe);
    }

    if (sd) {
        LocalFree(sd);
    }
}

} // namespace liuguang::server
