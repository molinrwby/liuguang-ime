#pragma once

#include "server/ui/smear_cursor.hpp"
#include "server/ui/ui_renderer.hpp"
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>

namespace liuguang::ui {

// Reusable per-pixel alpha layered overlay canvas backed by a 32-bit BGRA DIBSection.
struct LayeredCanvas {
    HWND     hwnd    = nullptr;
    HDC      mem_dc  = nullptr;
    HBITMAP  dib     = nullptr;
    HGDIOBJ  old_bmp = nullptr;
    int      width   = 0;
    int      height  = 0;
    int      x       = 0;
    int      y       = 0;
    bool     visible = false;

    bool Create(HINSTANCE hInst, const wchar_t* class_name, const wchar_t* title);
    bool EnsureSize(int w, int h);
    void Present(int screen_x, int screen_y);
    void Hide();
    void Destroy();
};

class D2DRenderer final : public IUIRenderer {
public:
    D2DRenderer() = default;
    ~D2DRenderer() override;

    bool Initialize(void* hinstance) override;
    void UpdateState(const ipc::UiStateSnapshot& snapshot) override;
    void UpdateCaretRect(const ipc::CaretRect& rect) override;
    void SetFxPaused(bool paused) override;
    void Tick(float dt_seconds) override;
    void Shutdown() override;

    void ConfigureStyle(float left_border_px, float bottom_border_px, float flow_speed, const SmearParams& smear);
    void SetDarkScene(bool dark);
    void SetPrismMode(bool prism);
    void SetSmearParams(const SmearParams& smear);
    void SetAlwaysShowCaret(bool always_visible);
    void SnapCaret(const ipc::CaretRect& rect);

    bool IsDarkScene() const { return dark_scene_; }
    bool IsPrismMode() const { return prism_mode_; }

private:
    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    bool EnsureTextFormats(float dpi_scale);
    void RenderCandidateBar(float dpi_scale);
    void RenderModeToast(float dpi_scale);
    void RenderSmearCursor(float dpi_scale);
    float EstimatePreeditWidth(const std::wstring& preedit, int caret_height) const;
    std::wstring FormatPreeditDisplay(const std::wstring& raw) const;

    HINSTANCE hinst_                  = nullptr;
    ID2D1Factory* d2d_factory_        = nullptr;
    IDWriteFactory* dwrite_factory_   = nullptr;
    ID2D1DCRenderTarget* dc_target_   = nullptr;

    IDWriteTextFormat* fmt_cjk_       = nullptr;
    IDWriteTextFormat* fmt_cjk_bold_  = nullptr;
    IDWriteTextFormat* fmt_mono_      = nullptr;
    IDWriteTextFormat* fmt_badge_     = nullptr;
    float format_dpi_scale_           = 0.0f;

    LayeredCanvas cand_canvas_{};
    LayeredCanvas caret_canvas_{};

    ipc::UiStateSnapshot state_{};
    SmearCursor smear_{};

    float left_border_px_   = 1.5f;
    float bottom_border_px_ = 1.0f;
    float flow_speed_       = 0.28f;
    float elapsed_seconds_  = 0.0f;
    float mode_toast_timer_ = 0.0f;
    bool  prev_is_chinese_  = true;
    bool  has_seen_state_   = false;
    bool  dark_scene_       = true;
    bool  prism_mode_       = false;
    bool  fx_paused_        = false;
};

} // namespace liuguang::ui
