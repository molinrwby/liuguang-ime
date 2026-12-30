#include "server/ui/d2d_renderer.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace liuguang::ui {

namespace {

constexpr const wchar_t* kOverlayClassName = L"LiuguangIME_OverlayWnd";

template <typename T>
void SafeRelease(T*& ptr) {
    if (ptr) {
        ptr->Release();
        ptr = nullptr;
    }
}

D2D1_COLOR_F ToD2D(const ColorRGBA& c, float alpha_override = -1.0f) {
    return D2D1::ColorF(c.r, c.g, c.b, alpha_override >= 0.0f ? alpha_override : c.a);
}

float GetCaretDpiScale(const ipc::CaretRect& rect) {
    POINT pt{rect.left, rect.top};
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    if (!mon) return 1.0f;
    HDC hdc = GetDC(nullptr);
    float dpi = static_cast<float>(GetDeviceCaps(hdc, LOGPIXELSX));
    ReleaseDC(nullptr, hdc);
    // Fallback to Per-Monitor DPI when available
    using GetDpiForMonitorFn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
    static auto fn = reinterpret_cast<GetDpiForMonitorFn>(
        GetProcAddress(GetModuleHandleW(L"shcore.dll"), "GetDpiForMonitor")
    );
    if (fn) {
        UINT dx = 96, dy = 96;
        if (SUCCEEDED(fn(mon, 0 /* MDT_EFFECTIVE_DPI */, &dx, &dy))) {
            dpi = static_cast<float>(dx);
        }
    }
    return std::max(1.0f, dpi / 96.0f);
}

} // namespace

bool LayeredCanvas::Create(HINSTANCE hInst, const wchar_t* class_name, const wchar_t* title) {
    const DWORD ex_style = WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_LAYERED;
    hwnd = CreateWindowExW(
        ex_style,
        class_name,
        title,
        WS_POPUP,
        0, 0, 1, 1,
        nullptr, nullptr, hInst, nullptr
    );
    if (!hwnd) return false;

    HDC screen_dc = GetDC(nullptr);
    mem_dc = CreateCompatibleDC(screen_dc);
    ReleaseDC(nullptr, screen_dc);
    return mem_dc != nullptr;
}

bool LayeredCanvas::EnsureSize(int w, int h) {
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    if (dib && w == width && h == height) {
        return true;
    }

    if (old_bmp && mem_dc) {
        SelectObject(mem_dc, old_bmp);
        old_bmp = nullptr;
    }
    if (dib) {
        DeleteObject(dib);
        dib = nullptr;
    }

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth       = w;
    bmi.bmiHeader.biHeight      = -h; // top-down
    bmi.bmiHeader.biPlanes      = 1;
    bmi.bmiHeader.biBitCount    = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    dib = CreateDIBSection(mem_dc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib) return false;

    old_bmp = SelectObject(mem_dc, dib);
    width   = w;
    height  = h;
    return true;
}

void LayeredCanvas::Present(int screen_x, int screen_y) {
    if (!hwnd || !mem_dc || !dib) return;

    x = screen_x;
    y = screen_y;

    POINT pt_dst{x, y};
    POINT pt_src{0, 0};
    SIZE  sz{width, height};
    BLENDFUNCTION bf{};
    bf.BlendOp             = AC_SRC_OVER;
    bf.BlendFlags          = 0;
    bf.SourceConstantAlpha = 255;
    bf.AlphaFormat         = AC_SRC_ALPHA;

    UpdateLayeredWindow(hwnd, nullptr, &pt_dst, &sz, mem_dc, &pt_src, 0, &bf, ULW_ALPHA);
    if (!visible) {
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        visible = true;
    }
    // Keep above the active editor window without stealing focus
    SetWindowPos(hwnd, HWND_TOPMOST, x, y, width, height, SWP_NOACTIVATE | SWP_NOSENDCHANGING);
}

void LayeredCanvas::Hide() {
    if (hwnd && visible) {
        ShowWindow(hwnd, SW_HIDE);
        visible = false;
    }
}

void LayeredCanvas::Destroy() {
    if (old_bmp && mem_dc) {
        SelectObject(mem_dc, old_bmp);
        old_bmp = nullptr;
    }
    if (dib) {
        DeleteObject(dib);
        dib = nullptr;
    }
    if (mem_dc) {
        DeleteDC(mem_dc);
        mem_dc = nullptr;
    }
    if (hwnd) {
        DestroyWindow(hwnd);
        hwnd = nullptr;
    }
    width = height = 0;
    visible = false;
}

D2DRenderer::~D2DRenderer() {
    Shutdown();
}

LRESULT CALLBACK D2DRenderer::WindowProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_MOUSEACTIVATE) {
        return MA_NOACTIVATE;
    }
    if (msg == WM_NCHITTEST) {
        return HTTRANSPARENT;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void D2DRenderer::ConfigureStyle(float left_border_px, float bottom_border_px, float flow_speed, const SmearParams& smear) {
    left_border_px_   = left_border_px;
    bottom_border_px_ = bottom_border_px;
    flow_speed_       = flow_speed;
    smear_.Configure(smear);
}

void D2DRenderer::SetDarkScene(bool dark) {
    dark_scene_ = dark;
}

void D2DRenderer::SetPrismMode(bool prism) {
    prism_mode_ = prism;
}

void D2DRenderer::SetSmearParams(const SmearParams& smear) {
    smear_.Configure(smear);
}

void D2DRenderer::SetAlwaysShowCaret(bool always_visible) {
    smear_.SetAlwaysVisible(always_visible);
}

void D2DRenderer::SnapCaret(const ipc::CaretRect& rect) {
    state_.caret = rect;
    if (rect.valid) {
        const float tip_x = static_cast<float>((rect.right > rect.left) ? rect.right : rect.left);
        smear_.SetTargetRect(
            tip_x,
            static_cast<float>(rect.top),
            static_cast<float>(rect.bottom),
            true
        );
    }
}

bool D2DRenderer::Initialize(void* hinstance) {
    hinst_ = static_cast<HINSTANCE>(hinstance);

    HRESULT hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &d2d_factory_);
    if (FAILED(hr)) return false;

    hr = DWriteCreateFactory(
        DWRITE_FACTORY_TYPE_SHARED,
        __uuidof(IDWriteFactory),
        reinterpret_cast<IUnknown**>(&dwrite_factory_)
    );
    if (FAILED(hr)) return false;

    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f // Physical pixels 1:1 with DPI-aware layered window coordinates
    );
    hr = d2d_factory_->CreateDCRenderTarget(&props, &dc_target_);
    if (FAILED(hr)) return false;

    dc_target_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    dc_target_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

    WNDCLASSEXW wc{};
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = WindowProc;
    wc.hInstance     = hinst_;
    wc.lpszClassName = kOverlayClassName;
    RegisterClassExW(&wc);

    if (!cand_canvas_.Create(hinst_, kOverlayClassName, L"LiuguangIME Candidates")) return false;
    if (!caret_canvas_.Create(hinst_, kOverlayClassName, L"LiuguangIME SmearCaret")) return false;

    return EnsureTextFormats(1.0f);
}

bool D2DRenderer::EnsureTextFormats(float dpi_scale) {
    if (std::fabs(dpi_scale - format_dpi_scale_) < 0.01f && fmt_cjk_) {
        return true;
    }

    SafeRelease(fmt_cjk_);
    SafeRelease(fmt_cjk_bold_);
    SafeRelease(fmt_mono_);
    SafeRelease(fmt_badge_);

    const float s = dpi_scale;
    HRESULT hr = dwrite_factory_->CreateTextFormat(
        L"Microsoft YaHei UI", nullptr,
        DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
        15.0f * s, L"zh-CN", &fmt_cjk_
    );
    if (FAILED(hr)) return false;
    fmt_cjk_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

    hr = dwrite_factory_->CreateTextFormat(
        L"Microsoft YaHei UI", nullptr,
        DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
        15.0f * s, L"zh-CN", &fmt_cjk_bold_
    );
    if (FAILED(hr)) return false;
    fmt_cjk_bold_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

    hr = dwrite_factory_->CreateTextFormat(
        L"Consolas", nullptr,
        DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
        12.5f * s, L"en-US", &fmt_mono_
    );
    if (FAILED(hr)) return false;
    fmt_mono_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

    hr = dwrite_factory_->CreateTextFormat(
        L"Microsoft YaHei UI", nullptr,
        DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
        12.5f * s, L"zh-CN", &fmt_badge_
    );
    if (FAILED(hr)) return false;
    fmt_badge_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

    format_dpi_scale_ = dpi_scale;
    return true;
}

std::wstring D2DRenderer::FormatPreeditDisplay(const std::wstring& raw) const {
    if (raw == L"liuguang")   return L"liu'guang";
    if (raw == L"lanzhi")     return L"lan'zhi";
    if (raw == L"shurufa")    return L"shu'ru'fa";
    if (raw == L"jijian")     return L"ji'jian";
    if (raw == L"guangdai")   return L"guang'dai";
    if (raw == L"laowu")      return L"lao'wu";
    if (raw == L"laowulaowu") return L"lao'wu'lao'wu";
    if (raw == L"nihao")      return L"ni'hao";
    if (raw == L"zhongwen")   return L"zhong'wen";
    return raw;
}

float D2DRenderer::EstimatePreeditWidth(const std::wstring& preedit, int caret_height) const {
    if (preedit.empty() || !dwrite_factory_) return 0.0f;
    const float font_px = std::clamp(static_cast<float>(caret_height) * 0.72f, 12.0f, 28.0f);
    IDWriteTextFormat* tmp_fmt = nullptr;
    if (FAILED(dwrite_factory_->CreateTextFormat(
            L"Microsoft YaHei UI", nullptr,
            DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
            font_px, L"zh-CN", &tmp_fmt)) || !tmp_fmt) {
        return 0.0f;
    }
    tmp_fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    float width = 0.0f;
    IDWriteTextLayout* layout = nullptr;
    if (SUCCEEDED(dwrite_factory_->CreateTextLayout(
            preedit.c_str(), static_cast<UINT32>(preedit.size()), tmp_fmt, 2000.0f, 100.0f, &layout)) && layout) {
        DWRITE_TEXT_METRICS tm{};
        if (SUCCEEDED(layout->GetMetrics(&tm))) {
            width = tm.widthIncludingTrailingWhitespace;
        }
        SafeRelease(layout);
    }
    SafeRelease(tmp_fmt);
    return width;
}

void D2DRenderer::UpdateState(const ipc::UiStateSnapshot& snapshot) {
    if (has_seen_state_ && snapshot.is_chinese != prev_is_chinese_) {
        mode_toast_timer_ = 0.9f;
    }
    prev_is_chinese_ = snapshot.is_chinese;
    has_seen_state_  = true;

    state_ = snapshot;
    if (snapshot.caret.valid) {
        float tip_x = static_cast<float>(snapshot.caret.left);
        const float real_x = static_cast<float>(snapshot.caret.right);
        if (snapshot.is_composing && !snapshot.preedit.empty()) {
            // In Chromium/Electron/Qt, KEYDN's real_x lags by 1 letter behind the new preedit.
            // Taking max(real_x, est_x) tracks the latest typed letter instantaneously!
            const int ch = std::max(16, snapshot.caret.bottom - snapshot.caret.top);
            const float est_x = static_cast<float>(snapshot.caret.left) + EstimatePreeditWidth(snapshot.preedit, ch);
            tip_x = (snapshot.preedit.size() > 1) ? std::max(real_x, est_x) : std::max(static_cast<float>(snapshot.caret.left), real_x);
        } else if (snapshot.caret.right > snapshot.caret.left + 4) {
            tip_x = real_x;
        }
        smear_.SetTargetRect(
            tip_x,
            static_cast<float>(snapshot.caret.top),
            static_cast<float>(snapshot.caret.bottom)
        );
    }
}

void D2DRenderer::UpdateCaretRect(const ipc::CaretRect& rect) {
    state_.caret = rect;
    if (rect.valid) {
        float tip_x = static_cast<float>(rect.left);
        if (rect.right > rect.left + 4) {
            tip_x = static_cast<float>(rect.right);
        } else if (state_.is_composing && !state_.preedit.empty()) {
            const int ch = std::max(16, rect.bottom - rect.top);
            tip_x = static_cast<float>(rect.left) + EstimatePreeditWidth(state_.preedit, ch);
        }
        smear_.SetTargetRect(
            tip_x,
            static_cast<float>(rect.top),
            static_cast<float>(rect.bottom)
        );
    }
}

void D2DRenderer::SetFxPaused(bool paused) {
    fx_paused_ = paused;
    if (fx_paused_) {
        cand_canvas_.Hide();
        caret_canvas_.Hide();
    }
}

void D2DRenderer::Tick(float dt_seconds) {
    if (fx_paused_ || !dc_target_) return;

    elapsed_seconds_ += dt_seconds;
    if (mode_toast_timer_ > 0.0f) {
        mode_toast_timer_ = std::max(0.0f, mode_toast_timer_ - dt_seconds);
    }
    smear_.Update(dt_seconds);

    if (!state_.caret.valid) {
        if (state_.is_composing || mode_toast_timer_ > 0.0f) {
            HWND fg = GetForegroundWindow();
            RECT wr{};
            if (fg && GetWindowRect(fg, &wr)) {
                state_.caret.left   = wr.left + 80;
                state_.caret.top    = wr.bottom - 110;
                state_.caret.right  = wr.left + 82;
                state_.caret.bottom = wr.bottom - 88;
                state_.caret.valid  = true;
            }
        }
        if (!state_.caret.valid) {
            cand_canvas_.Hide();
            caret_canvas_.Hide();
            return;
        }
    }

    const float dpi_scale = GetCaretDpiScale(state_.caret);
    EnsureTextFormats(dpi_scale);

    // 1. Render Smear Cursor overlay
    RenderSmearCursor(dpi_scale);

    // 2. Render L-border Candidate Bar overlay or brief 中/EN mode-switch pill
    if (state_.is_composing && !state_.candidates.empty()) {
        RenderCandidateBar(dpi_scale);
    } else if (mode_toast_timer_ > 0.0f) {
        RenderModeToast(dpi_scale);
    } else {
        cand_canvas_.Hide();
    }
}

void D2DRenderer::RenderModeToast(float dpi_scale) {
    const float s = dpi_scale;
    const float fade = (mode_toast_timer_ < 0.25f) ? (mode_toast_timer_ / 0.25f) : 1.0f;
    const int win_w = static_cast<int>(std::ceil(56.0f * s));
    const int win_h = static_cast<int>(std::ceil(28.0f * s));
    if (!cand_canvas_.EnsureSize(win_w, win_h)) return;

    RECT rc{0, 0, win_w, win_h};
    if (FAILED(dc_target_->BindDC(cand_canvas_.mem_dc, &rc))) return;

    dc_target_->BeginDraw();
    dc_target_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));

    const float bar_w = static_cast<float>(win_w);
    const float bar_h = static_cast<float>(win_h);

    D2D1_GRADIENT_STOP bg_stops[2];
    if (dark_scene_) {
        bg_stops[0] = {0.0f, D2D1::ColorF(15.0f / 255.0f, 18.0f / 255.0f, 30.0f / 255.0f, 0.88f * fade)};
        bg_stops[1] = {1.0f, D2D1::ColorF(17.0f / 255.0f, 20.0f / 255.0f, 34.0f / 255.0f, 0.22f * fade)};
    } else {
        bg_stops[0] = {0.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.94f * fade)};
        bg_stops[1] = {1.0f, D2D1::ColorF(248.0f / 255.0f, 250.0f / 255.0f, 1.0f, 0.24f * fade)};
    }
    ID2D1GradientStopCollection* bg_coll = nullptr;
    if (SUCCEEDED(dc_target_->CreateGradientStopCollection(bg_stops, 2, &bg_coll))) {
        ID2D1LinearGradientBrush* bg_brush = nullptr;
        if (SUCCEEDED(dc_target_->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, 0), D2D1::Point2F(bar_w, 0)),
            bg_coll, &bg_brush))) {
            dc_target_->FillRectangle(D2D1::RectF(0, 0, bar_w, bar_h), bg_brush);
            SafeRelease(bg_brush);
        }
        SafeRelease(bg_coll);
    }

    const float time_phase = elapsed_seconds_ * flow_speed_;
    const ColorRGBA c_left = SmearCursor::SampleBluePurpleFlow(-time_phase, dark_scene_, 0.95f * fade, prism_mode_);
    const ColorRGBA c_bot  = SmearCursor::SampleBluePurpleFlow(0.35f - time_phase, dark_scene_, 0.90f * fade, prism_mode_);
    ID2D1SolidColorBrush* brush = nullptr;
    if (SUCCEEDED(dc_target_->CreateSolidColorBrush(ToD2D(c_left), &brush))) {
        const float left_x = std::floor(0.75f * s) + 0.5f;
        const float bot_y  = bar_h - 0.5f;
        dc_target_->DrawLine(D2D1::Point2F(left_x, 0.0f), D2D1::Point2F(left_x, bot_y), brush, left_border_px_ * s);
        brush->SetColor(ToD2D(c_bot));
        dc_target_->DrawLine(D2D1::Point2F(left_x, bot_y), D2D1::Point2F(bar_w * 0.85f, bot_y), brush, bottom_border_px_ * s);

        const wchar_t* label = state_.is_chinese ? L"中" : L"EN";
        brush->SetColor(ToD2D(c_left, fade));
        dc_target_->DrawTextW(label, static_cast<UINT32>(wcslen(label)), fmt_badge_,
            D2D1::RectF(12.0f * s, 5.0f * s, bar_w, bar_h), brush);
        SafeRelease(brush);
    }

    if (SUCCEEDED(dc_target_->EndDraw())) {
        const int pos_x = state_.caret.left;
        const int pos_y = state_.caret.bottom + static_cast<int>(8.0f * s);
        cand_canvas_.Present(pos_x, pos_y);
    }
}

void D2DRenderer::RenderSmearCursor(float dpi_scale) {
    if (smear_.IsIdleHidden()) {
        caret_canvas_.Hide();
        return;
    }

    const auto quad = smear_.GetQuad();
    const float pad = 42.0f * dpi_scale;

    float min_x = quad[0].x, max_x = quad[0].x;
    float min_y = quad[0].y, max_y = quad[0].y;
    for (const auto& p : quad) {
        min_x = std::min(min_x, p.x);
        max_x = std::max(max_x, p.x);
        min_y = std::min(min_y, p.y);
        max_y = std::max(max_y, p.y);
    }

    const int win_x = static_cast<int>(std::floor(min_x - pad));
    const int win_y = static_cast<int>(std::floor(min_y - pad));
    const int win_w = std::max(32, static_cast<int>(std::ceil((max_x - min_x) + pad * 2.0f)));
    const int win_h = std::max(32, static_cast<int>(std::ceil((max_y - min_y) + pad * 2.0f)));

    if (!caret_canvas_.EnsureSize(win_w, win_h)) return;

    RECT rc{0, 0, win_w, win_h};
    if (FAILED(dc_target_->BindDC(caret_canvas_.mem_dc, &rc))) return;

    dc_target_->BeginDraw();
    dc_target_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));

    const float ox = static_cast<float>(win_x);
    const float oy = static_cast<float>(win_y);
    const float flow_shift = elapsed_seconds_ * (flow_speed_ * 0.78f);
    const float breathe = smear_.GetBreatheAlpha() * smear_.GetMotionAlpha();
    const float stretch_boost = std::min(1.0f, smear_.GetStretchAmount() / (38.0f * dpi_scale));

    const ColorRGBA c_tail = SmearCursor::SampleBluePurpleFlow(0.50f - flow_shift, dark_scene_, (dark_scene_ ? 0.56f : 0.26f) * breathe, prism_mode_);
    const ColorRGBA c_mid  = SmearCursor::SampleBluePurpleFlow(0.25f - flow_shift, dark_scene_, (dark_scene_ ? 0.82f : 0.40f) * breathe, prism_mode_);
    const ColorRGBA c_head = SmearCursor::SampleBluePurpleFlow(0.00f - flow_shift, dark_scene_, (dark_scene_ ? 0.98f : 0.62f) * breathe, prism_mode_);

    // Build 4-corner polygon geometry
    ID2D1PathGeometry* geo = nullptr;
    if (SUCCEEDED(d2d_factory_->CreatePathGeometry(&geo)) && geo) {
        ID2D1GeometrySink* sink = nullptr;
        if (SUCCEEDED(geo->Open(&sink)) && sink) {
            sink->BeginFigure(D2D1::Point2F(quad[0].x - ox, quad[0].y - oy), D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLine(D2D1::Point2F(quad[1].x - ox, quad[1].y - oy));
            sink->AddLine(D2D1::Point2F(quad[2].x - ox, quad[2].y - oy));
            sink->AddLine(D2D1::Point2F(quad[3].x - ox, quad[3].y - oy));
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            sink->Close();
            SafeRelease(sink);
        }

        // Soft ambient glow halo behind the smear quad (2 lightweight translucent stroke passes)
        ID2D1SolidColorBrush* halo_brush = nullptr;
        const float glow_a1 = (dark_scene_ ? (0.14f + 0.10f * stretch_boost) : 0.04f) * breathe;
        const float glow_a2 = (dark_scene_ ? (0.07f + 0.07f * stretch_boost) : 0.018f) * breathe;
        if (SUCCEEDED(dc_target_->CreateSolidColorBrush(ToD2D(c_mid, glow_a1), &halo_brush))) {
            dc_target_->DrawGeometry(geo, halo_brush, (8.0f + 5.0f * stretch_boost) * dpi_scale);
            halo_brush->SetColor(ToD2D(c_mid, glow_a2));
            dc_target_->DrawGeometry(geo, halo_brush, (16.0f + 10.0f * stretch_boost) * dpi_scale);
            SafeRelease(halo_brush);
        }

        // Main gradient fill: tail (soft violet) -> head (sky blue)
        const bool moving_right = smear_.IsMovingRight();
        D2D1_POINT_2F g_start = moving_right
            ? D2D1::Point2F(min_x - ox, ((quad[0].y + quad[3].y) * 0.5f) - oy)
            : D2D1::Point2F(max_x - ox, ((quad[1].y + quad[2].y) * 0.5f) - oy);
        D2D1_POINT_2F g_end = moving_right
            ? D2D1::Point2F(max_x - ox, ((quad[1].y + quad[2].y) * 0.5f) - oy)
            : D2D1::Point2F(min_x - ox, ((quad[0].y + quad[3].y) * 0.5f) - oy);

        D2D1_GRADIENT_STOP stops[3] = {
            {0.0f, ToD2D(c_tail)},
            {0.52f, ToD2D(c_mid)},
            {1.0f, ToD2D(c_head)}
        };
        ID2D1GradientStopCollection* stop_coll = nullptr;
        if (SUCCEEDED(dc_target_->CreateGradientStopCollection(stops, 3, &stop_coll))) {
            ID2D1LinearGradientBrush* grad_brush = nullptr;
            if (SUCCEEDED(dc_target_->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(g_start, g_end), stop_coll, &grad_brush))) {
                dc_target_->FillGeometry(geo, grad_brush);
                SafeRelease(grad_brush);
            }
            SafeRelease(stop_coll);
        }

        SafeRelease(geo);
    }

    // Crisp leading edge line for razor sharpness when resting
    D2D1_POINT_2F lead_p0, lead_p1;
    if (smear_.IsMovingRight()) {
        lead_p0 = D2D1::Point2F(quad[1].x - ox, quad[1].y - oy);
        lead_p1 = D2D1::Point2F(quad[2].x - ox, quad[2].y - oy);
    } else {
        lead_p0 = D2D1::Point2F(quad[0].x - ox, quad[0].y - oy);
        lead_p1 = D2D1::Point2F(quad[3].x - ox, quad[3].y - oy);
    }
    ID2D1SolidColorBrush* edge_brush = nullptr;
    const D2D1_COLOR_F edge_color = dark_scene_
        ? D2D1::ColorF(224.0f / 255.0f, 242.0f / 255.0f, 254.0f / 255.0f, 0.94f * breathe)
        : D2D1::ColorF(37.0f / 255.0f, 99.0f / 255.0f, 235.0f / 255.0f, 0.66f * breathe);
    if (SUCCEEDED(dc_target_->CreateSolidColorBrush(edge_color, &edge_brush))) {
        dc_target_->DrawLine(lead_p0, lead_p1, edge_brush, 1.5f * dpi_scale);
        SafeRelease(edge_brush);
    }

    if (SUCCEEDED(dc_target_->EndDraw())) {
        caret_canvas_.Present(win_x, win_y);
    }
}

void D2DRenderer::RenderCandidateBar(float dpi_scale) {
    const float s = dpi_scale;
    const float pad_left  = 14.0f * s;
    const float pad_right = 20.0f * s;
    const float pad_top   = 8.0f * s;
    const float row_gap   = 26.0f * s;
    const float item_gap  = 16.0f * s;

    const std::wstring preedit_disp = FormatPreeditDisplay(state_.preedit);
    const std::wstring page_text    = state_.is_last_page
        ? (std::to_wstring(state_.page_index + 1) + L"/" + std::to_wstring(state_.page_index + 1))
        : (std::to_wstring(state_.page_index + 1) + L"/+");

    // Measure candidates to size the overlay snugly
    struct MeasuredCand {
        std::wstring index_str;
        std::wstring word_str;
        float index_w = 0.0f;
        float word_w  = 0.0f;
        float total_w = 0.0f;
    };
    std::vector<MeasuredCand> measured;
    float cands_width = 0.0f;

    auto measure_text = [&](const std::wstring& txt, IDWriteTextFormat* fmt) -> float {
        IDWriteTextLayout* layout = nullptr;
        float w = 0.0f;
        if (SUCCEEDED(dwrite_factory_->CreateTextLayout(txt.c_str(), static_cast<UINT32>(txt.size()), fmt, 2000.0f, 100.0f, &layout))) {
            DWRITE_TEXT_METRICS tm{};
            if (SUCCEEDED(layout->GetMetrics(&tm))) {
                w = tm.widthIncludingTrailingWhitespace;
            }
            SafeRelease(layout);
        }
        return w;
    };

    const size_t max_items = std::min<size_t>(state_.candidates.size(), 9);
    for (size_t i = 0; i < max_items; ++i) {
        MeasuredCand m;
        m.index_str = std::to_wstring(i + 1) + L".";
        m.word_str  = state_.candidates[i].text;
        m.index_w   = measure_text(m.index_str, fmt_mono_);
        const bool is_act = (static_cast<int32_t>(i) == state_.active_index);
        m.word_w    = measure_text(m.word_str, is_act ? fmt_cjk_bold_ : fmt_cjk_);
        m.total_w   = m.index_w + 4.0f * s + m.word_w;
        cands_width += m.total_w;
        if (i + 1 < max_items) cands_width += item_gap;
        measured.push_back(std::move(m));
    }

    const float preedit_w = measure_text(L"中", fmt_badge_) + 10.0f * s + measure_text(preedit_disp, fmt_mono_) + 32.0f * s + measure_text(page_text, fmt_mono_);
    const float bar_w = std::clamp(pad_left + std::max(cands_width, preedit_w) + pad_right, 236.0f * s, 680.0f * s);
    const float bar_h = 66.0f * s;

    const int win_w = static_cast<int>(std::ceil(bar_w));
    const int win_h = static_cast<int>(std::ceil(bar_h));
    if (!cand_canvas_.EnsureSize(win_w, win_h)) return;

    RECT rc{0, 0, win_w, win_h};
    if (FAILED(dc_target_->BindDC(cand_canvas_.mem_dc, &rc))) return;

    dc_target_->BeginDraw();
    dc_target_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));

    // 1. Subtle translucent backdrop fading softly to the right (no outer box borders!)
    D2D1_GRADIENT_STOP bg_stops[3];
    if (dark_scene_) {
        bg_stops[0] = {0.00f, D2D1::ColorF(15.0f / 255.0f, 18.0f / 255.0f, 30.0f / 255.0f, 0.86f)};
        bg_stops[1] = {0.76f, D2D1::ColorF(17.0f / 255.0f, 20.0f / 255.0f, 34.0f / 255.0f, 0.56f)};
        bg_stops[2] = {1.00f, D2D1::ColorF(17.0f / 255.0f, 20.0f / 255.0f, 34.0f / 255.0f, 0.14f)};
    } else {
        bg_stops[0] = {0.00f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.94f)};
        bg_stops[1] = {0.76f, D2D1::ColorF(248.0f / 255.0f, 250.0f / 255.0f, 1.0f, 0.68f)};
        bg_stops[2] = {1.00f, D2D1::ColorF(248.0f / 255.0f, 250.0f / 255.0f, 1.0f, 0.18f)};
    }
    ID2D1GradientStopCollection* bg_coll = nullptr;
    if (SUCCEEDED(dc_target_->CreateGradientStopCollection(bg_stops, 3, &bg_coll))) {
        ID2D1LinearGradientBrush* bg_brush = nullptr;
        if (SUCCEEDED(dc_target_->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, 0), D2D1::Point2F(bar_w, 0)),
            bg_coll, &bg_brush))) {
            dc_target_->FillRectangle(D2D1::RectF(0, 0, bar_w, bar_h), bg_brush);
            SafeRelease(bg_brush);
        }
        SafeRelease(bg_coll);
    }

    // 2. Razor-thin seamless flowing L-border: Left (1.5px) + Bottom (1.0px), NO top/right, NO thick glow
    const float time_phase = elapsed_seconds_ * flow_speed_;
    const float total_len  = bar_h + bar_w;
    const float step       = 3.0f * s;
    const float left_x     = std::floor(0.75f * s) + 0.5f;
    const float bottom_y   = static_cast<float>(win_h) - 0.5f;

    ID2D1SolidColorBrush* line_brush = nullptr;
    if (SUCCEEDED(dc_target_->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &line_brush))) {
        auto point_at = [&](float dist, bool& is_left, float& right_fade) -> D2D1_POINT_2F {
            if (dist <= bar_h) {
                is_left = true;
                right_fade = 1.0f;
                return D2D1::Point2F(left_x, dist);
            }
            const float bx = dist - bar_h;
            const float frac = bx / std::max(1.0f, bar_w);
            is_left = false;
            right_fade = (frac < 0.72f) ? 1.0f : std::max(0.0f, 1.0f - (frac - 0.72f) / 0.28f);
            return D2D1::Point2F(left_x + bx, bottom_y);
        };

        for (float d = 0.0f; d < total_len; d += step) {
            const float d_next = std::min(total_len, d + step + 0.6f);
            bool is_left0 = true, is_left1 = true;
            float fade0 = 1.0f, fade1 = 1.0f;
            const D2D1_POINT_2F p0 = point_at(d, is_left0, fade0);
            const D2D1_POINT_2F p1 = point_at(d_next, is_left1, fade1);
            const float alpha = (dark_scene_ ? 0.94f : 0.90f) * fade0;
            if (alpha <= 0.01f) continue;

            const float u = d / std::max(1.0f, total_len);
            const ColorRGBA col = SmearCursor::SampleBluePurpleFlow(u * 0.92f - time_phase, dark_scene_, alpha, prism_mode_);
            line_brush->SetColor(ToD2D(col));
            dc_target_->DrawLine(p0, p1, line_brush, (is_left0 ? left_border_px_ : bottom_border_px_) * s);
        }
        SafeRelease(line_brush);
    }

    // Colors for text & accents synced with flowing head/mid/tail
    const ColorRGBA head_col = SmearCursor::SampleBluePurpleFlow(-time_phase, dark_scene_, 1.0f, prism_mode_);
    const ColorRGBA mid_col  = SmearCursor::SampleBluePurpleFlow(0.28f - time_phase, dark_scene_, 1.0f, prism_mode_);
    const ColorRGBA tail_col = SmearCursor::SampleBluePurpleFlow(0.55f - time_phase, dark_scene_, 1.0f, prism_mode_);

    const D2D1_COLOR_F text_main   = dark_scene_ ? D2D1::ColorF(238.0f / 255.0f, 242.0f / 255.0f, 1.0f, 0.92f)
                                                 : D2D1::ColorF(30.0f / 255.0f, 32.0f / 255.0f, 48.0f / 255.0f, 0.92f);
    const D2D1_COLOR_F text_active = dark_scene_ ? D2D1::ColorF(219.0f / 255.0f, 234.0f / 255.0f, 254.0f / 255.0f, 1.0f)
                                                 : D2D1::ColorF(67.0f / 255.0f, 56.0f / 255.0f, 202.0f / 255.0f, 1.0f);
    const D2D1_COLOR_F text_muted  = dark_scene_ ? D2D1::ColorF(203.0f / 255.0f, 213.0f / 255.0f, 225.0f / 255.0f, 0.50f)
                                                 : D2D1::ColorF(51.0f / 255.0f, 65.0f / 255.0f, 85.0f / 255.0f, 0.50f);

    ID2D1SolidColorBrush* text_brush = nullptr;
    if (SUCCEEDED(dc_target_->CreateSolidColorBrush(text_main, &text_brush))) {
        // 3. Top row: flowing '中' badge + preedit + page indicator
        text_brush->SetColor(ToD2D(head_col));
        dc_target_->DrawTextW(L"中", 1, fmt_badge_, D2D1::RectF(pad_left, pad_top, pad_left + 20.0f * s, pad_top + 20.0f * s), text_brush);

        text_brush->SetColor(text_main);
        dc_target_->DrawTextW(
            preedit_disp.c_str(), static_cast<UINT32>(preedit_disp.size()), fmt_mono_,
            D2D1::RectF(pad_left + 20.0f * s, pad_top + 1.0f * s, bar_w - 48.0f * s, pad_top + 20.0f * s),
            text_brush
        );

        text_brush->SetColor(text_muted);
        const float page_w = measure_text(page_text, fmt_mono_);
        dc_target_->DrawTextW(
            page_text.c_str(), static_cast<UINT32>(page_text.size()), fmt_mono_,
            D2D1::RectF(bar_w - pad_right - page_w, pad_top + 1.0f * s, bar_w, pad_top + 20.0f * s),
            text_brush
        );

        // 4. Bottom row: horizontal candidates + flowing underline on active item
        float cx = pad_left;
        const float cy = pad_top + row_gap;
        for (size_t i = 0; i < measured.size(); ++i) {
            const auto& m = measured[i];
            const bool is_act = (static_cast<int32_t>(i) == state_.active_index);

            text_brush->SetColor(is_act ? ToD2D(mid_col) : text_muted);
            dc_target_->DrawTextW(
                m.index_str.c_str(), static_cast<UINT32>(m.index_str.size()), fmt_mono_,
                D2D1::RectF(cx, cy + 3.0f * s, cx + m.index_w + 4.0f * s, cy + 24.0f * s),
                text_brush
            );

            text_brush->SetColor(is_act ? text_active : text_main);
            dc_target_->DrawTextW(
                m.word_str.c_str(), static_cast<UINT32>(m.word_str.size()), is_act ? fmt_cjk_bold_ : fmt_cjk_,
                D2D1::RectF(cx + m.index_w + 4.0f * s, cy, cx + m.total_w + 6.0f * s, cy + 24.0f * s),
                text_brush
            );

            if (is_act) {
                const float uy = cy + 22.0f * s;
                // Leading tiny dot
                text_brush->SetColor(ToD2D(head_col));
                dc_target_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + 2.0f * s, uy), 1.8f * s, 1.8f * s), text_brush);

                // Flowing gradient underline fading cleanly right
                D2D1_GRADIENT_STOP ul_stops[4] = {
                    {0.00f, ToD2D(head_col, 1.0f)},
                    {0.48f, ToD2D(mid_col,  1.0f)},
                    {0.82f, ToD2D(tail_col, 0.85f)},
                    {1.00f, ToD2D(tail_col, 0.0f)}
                };
                ID2D1GradientStopCollection* ul_coll = nullptr;
                if (SUCCEEDED(dc_target_->CreateGradientStopCollection(ul_stops, 4, &ul_coll))) {
                    ID2D1LinearGradientBrush* ul_brush = nullptr;
                    const float ul_x0 = cx + 6.0f * s;
                    const float ul_x1 = cx + m.total_w;
                    if (SUCCEEDED(dc_target_->CreateLinearGradientBrush(
                        D2D1::LinearGradientBrushProperties(D2D1::Point2F(ul_x0, uy), D2D1::Point2F(ul_x1, uy)),
                        ul_coll, &ul_brush))) {
                        dc_target_->DrawLine(D2D1::Point2F(ul_x0, uy), D2D1::Point2F(ul_x1, uy), ul_brush, 1.5f * s);
                        SafeRelease(ul_brush);
                    }
                    SafeRelease(ul_coll);
                }
            }

            cx += m.total_w + item_gap;
        }

        SafeRelease(text_brush);
    }

    if (SUCCEEDED(dc_target_->EndDraw())) {
        // Position neatly below the caret, clamped to current monitor work area
        POINT pt{state_.caret.left, state_.caret.bottom};
        HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        int pos_x = state_.caret.left;
        int pos_y = state_.caret.bottom + static_cast<int>(8.0f * s);
        if (mon && GetMonitorInfoW(mon, &mi)) {
            if (pos_x + win_w > mi.rcWork.right - 8) {
                pos_x = mi.rcWork.right - win_w - 8;
            }
            if (pos_x < mi.rcWork.left + 8) {
                pos_x = mi.rcWork.left + 8;
            }
            if (pos_y + win_h > mi.rcWork.bottom - 8) {
                pos_y = state_.caret.top - win_h - static_cast<int>(8.0f * s);
            }
        }
        cand_canvas_.Present(pos_x, pos_y);
    }
}

void D2DRenderer::Shutdown() {
    cand_canvas_.Destroy();
    caret_canvas_.Destroy();

    SafeRelease(fmt_badge_);
    SafeRelease(fmt_mono_);
    SafeRelease(fmt_cjk_bold_);
    SafeRelease(fmt_cjk_);
    SafeRelease(dc_target_);
    SafeRelease(dwrite_factory_);
    SafeRelease(d2d_factory_);
    format_dpi_scale_ = 0.0f;
}

} // namespace liuguang::ui
