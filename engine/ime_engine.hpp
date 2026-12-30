#pragma once

#include "protocol/ipc_protocol.hpp"

namespace liuguang::engine {

enum class KeyProcessResult {
    NotHandled,
    Handled,
    Committed
};

class IImeEngine {
public:
    virtual ~IImeEngine() = default;

    virtual bool Initialize(const std::wstring& dll_dir, const std::wstring& user_dir) = 0;
    virtual KeyProcessResult ProcessKey(const ipc::KeyEventPayload& key) = 0;
    virtual ipc::UiStateSnapshot GetSnapshot() const = 0;
    virtual void ToggleMode() = 0;
    virtual void SetMode(bool is_chinese) = 0;
    virtual void Reset() = 0;
    virtual void ClearContext() {}
    virtual void Shutdown() = 0;
    virtual std::wstring EngineDisplayName() const { return L"内置词库"; }
};

} // namespace liuguang::engine
