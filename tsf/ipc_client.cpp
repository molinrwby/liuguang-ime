#include "tsf/ipc_client.hpp"

#include <atomic>
#include <string>

namespace liuguang::tsf {

namespace {

std::atomic<ULONGLONG> g_last_launch_ms{0};

void TryAutoLaunchServer() {
    const ULONGLONG now = GetTickCount64();
    ULONGLONG prev = g_last_launch_ms.load();
    if (prev != 0 && (now - prev) < 5000) {
        return;
    }
    if (!g_last_launch_ms.compare_exchange_strong(prev, now)) {
        return;
    }

    HMODULE self_mod = nullptr;
    if (!GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&TryAutoLaunchServer),
            &self_mod) || !self_mod) {
        return;
    }

    wchar_t mod_path[MAX_PATH * 2]{};
    const DWORD len = GetModuleFileNameW(self_mod, mod_path, static_cast<DWORD>(std::size(mod_path)));
    if (len == 0) return;

    std::wstring dir(mod_path, len);
    const size_t slash = dir.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return;
    dir.resize(slash);

    const std::wstring exe_path = dir + L"\\liuguang_server.exe";
    if (GetFileAttributesW(exe_path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        return;
    }

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::wstring cmd = L"\"" + exe_path + L"\"";
    if (CreateProcessW(
            exe_path.c_str(),
            cmd.data(),
            nullptr,
            nullptr,
            FALSE,
            DETACHED_PROCESS | CREATE_NO_WINDOW,
            nullptr,
            dir.c_str(),
            &si,
            &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

} // namespace

bool IpcClient::Send(const ipc::PipeRequest& req, ipc::PipeResponse& resp, DWORD timeout_ms) {
    HANDLE pipe = INVALID_HANDLE_VALUE;

    for (int attempt = 0; attempt < 2; ++attempt) {
        pipe = CreateFileW(
            ipc::kPipeName,
            GENERIC_READ | GENERIC_WRITE,
            0,
            nullptr,
            OPEN_EXISTING,
            0,
            nullptr
        );
        if (pipe != INVALID_HANDLE_VALUE) break;

        const DWORD err = GetLastError();
        if (err == ERROR_FILE_NOT_FOUND) {
            // Silently bring up liuguang_server.exe on demand (just like Sogou/Weasel)
            TryAutoLaunchServer();
            return false;
        }
        if (err != ERROR_PIPE_BUSY) {
            return false;
        }
        if (!WaitNamedPipeW(ipc::kPipeName, timeout_ms)) {
            return false;
        }
    }

    if (pipe == INVALID_HANDLE_VALUE) return false;

    const bool ok = ipc::WriteRequest(pipe, req) && ipc::ReadResponse(pipe, resp);
    CloseHandle(pipe);
    return ok;
}

} // namespace liuguang::tsf
