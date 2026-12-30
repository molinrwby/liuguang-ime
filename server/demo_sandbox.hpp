#pragma once

#include "engine/ime_engine.hpp"
#include "server/ui/d2d_renderer.hpp"
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <array>
#include <atomic>
#include <string>
#include <thread>
#include <vector>

namespace liuguang::server {

// Interactive desktop sandbox window for testing the real Direct2D flowing L-border
// and 4-corner Smear Cursor overlays outside any browser.
class DemoSandbox {
public:
    DemoSandbox(engine::IImeEngine& engine, ui::D2DRenderer& renderer);
    ~DemoSandbox();

    void ConfigureAsyncEngineInit(std::wstring dll_dir, std::wstring user_dir);
    int Run(HINSTANCE hInstance);

private:
    enum class DemoOp {
        TypeChar,
        CommitWord,
        Backspace,
        SwitchLine2,
        ResetAndOpen
    };
    struct DemoStep {
        DWORD    at_ms = 0;
        DemoOp   op    = DemoOp::TypeChar;
        wchar_t  ch    = 0;
        std::wstring word;
    };

    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp);

    bool InitGraphics();
    void ShutdownGraphics();
    void ApplyWindowTheme();
    void Paint();
    void PushCaretAndState(bool snap = false);
    ipc::CaretRect ComputeCaretScreenRect();
    void StartAutoDemo();
    void StopAutoDemo();
    void AdvanceAutoDemo(DWORD now_ms);
    void CycleTrailPreset();
    void ToggleFlowMode();
    void ToggleScene();

    engine::IImeEngine& engine_;
    ui::D2DRenderer&    renderer_;

    HWND hwnd_                         = nullptr;
    ID2D1Factory* d2d_factory_         = nullptr;
    IDWriteFactory* dwrite_factory_    = nullptr;
    ID2D1HwndRenderTarget* target_     = nullptr;
    IDWriteTextFormat* fmt_editor_     = nullptr;
    IDWriteTextFormat* fmt_ui_         = nullptr;
    IDWriteTextFormat* fmt_hint_       = nullptr;
    float dpi_scale_                   = 1.0f;

    std::array<std::wstring, 2> lines_{L"", L""};
    int  active_line_       = 0;
    int  trail_preset_idx_  = 0;
    bool dark_scene_        = true;
    bool shift_down_        = false;
    bool shift_combo_used_  = false;

    bool                  demo_active_   = false;
    DWORD                 demo_start_ms_ = 0;
    size_t                demo_cursor_   = 0;
    std::vector<DemoStep> demo_steps_;

    std::wstring      async_dll_dir_;
    std::wstring      async_user_dir_;
    bool              async_init_configured_ = false;
    std::atomic<bool> engine_ready_{true};
    std::thread       loader_thread_;
};

} // namespace liuguang::server
