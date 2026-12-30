#pragma once

#include "protocol/ipc_protocol.hpp"

namespace liuguang::ui {

// Swappable UI renderer interface — completely decoupled from IME engine and TSF shell.
class IUIRenderer {
public:
    virtual ~IUIRenderer() = default;

    virtual bool Initialize(void* hinstance) = 0;
    virtual void UpdateState(const ipc::UiStateSnapshot& snapshot) = 0;
    virtual void UpdateCaretRect(const ipc::CaretRect& rect) = 0;
    virtual void SetFxPaused(bool paused) = 0;
    virtual void Tick(float dt_seconds) = 0;
    virtual void Shutdown() = 0;
};

} // namespace liuguang::ui
