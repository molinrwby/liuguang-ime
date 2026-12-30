#include "server/demo_sandbox.hpp"

#include <dwmapi.h>
#include <algorithm>
#include <chrono>

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif

namespace liuguang::server {

namespace {

constexpr const wchar_t* kSandboxClassName = L"LiuguangIME_DemoSandbox";
constexpr UINT_PTR kFrameTimerId    = 101;
constexpr UINT     kFrameIntervalMs = 16;
constexpr UINT     kMsgEngineReady  = WM_APP + 1;

struct TrailPreset {
    const wchar_t* label;
    float lead;
    float trail;
    float skew;
};

constexpr TrailPreset kTrailPresets[] = {
    {L"丝滑",   34.0f, 11.5f, 0.18f},
    {L"利落",   44.0f, 18.5f, 0.14f},
    {L"强滞留", 30.0f,  7.4f, 0.22f}
};

template <typename T>
void SafeRelease(T*& ptr) {
    if (ptr) {
        ptr->Release();
        ptr = nullptr;
    }
}

float GetWindowDpiScale(HWND hwnd) {
    using GetDpiForWindowFn = UINT(WINAPI*)(HWND);
    static auto fn = reinterpret_cast<GetDpiForWindowFn>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow")
    );
    if (fn && hwnd) {
        return std::max(1.0f, static_cast<float>(fn(hwnd)) / 96.0f);
    }
    return 1.0f;
}

} // namespace

DemoSandbox::DemoSandbox(engine::IImeEngine& engine, ui::D2DRenderer& renderer)
    : engine_(engine), renderer_(renderer) {}

DemoSandbox::~DemoSandbox() {
    if (loader_thread_.joinable()) {
        loader_thread_.join();
    }
    ShutdownGraphics();
}

void DemoSandbox::ConfigureAsyncEngineInit(std::wstring dll_dir, std::wstring user_dir) {
    async_dll_dir_         = std::move(dll_dir);
    async_user_dir_        = std::move(user_dir);
    async_init_configured_ = true;
    engine_ready_.store(false);
}

LRESULT CALLBACK DemoSandbox::WindowProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    DemoSandbox* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = static_cast<DemoSandbox*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<DemoSandbox*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }

    if (self) {
        return self->HandleMessage(msg, wp, lp);
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int DemoSandbox::Run(HINSTANCE hInstance) {
    WNDCLASSEXW wc{};
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = WindowProc;
    wc.hInstance     = hInstance;
    wc.hCursor       = LoadCursorW(nullptr, IDC_IBEAM);
    wc.lpszClassName = kSandboxClassName;
    RegisterClassExW(&wc);

    HDC screen_dc = GetDC(nullptr);
    const float sys_scale = std::max(1.0f, static_cast<float>(GetDeviceCaps(screen_dc, LOGPIXELSX)) / 96.0f);
    ReleaseDC(nullptr, screen_dc);

    const int win_w = static_cast<int>(780.0f * sys_scale);
    const int win_h = static_cast<int>(310.0f * sys_scale);
    const int sx = (GetSystemMetrics(SM_CXSCREEN) - win_w) / 2;
    const int sy = (GetSystemMetrics(SM_CYSCREEN) - win_h) / 2 - static_cast<int>(40.0f * sys_scale);

    hwnd_ = CreateWindowExW(
        0,
        kSandboxClassName,
        L"流光蓝紫 · M2 真机交互测试窗",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        sx, sy, win_w, win_h,
        nullptr, nullptr, hInstance, this
    );
    if (!hwnd_) return 1;

    dpi_scale_ = GetWindowDpiScale(hwnd_);
    if (!InitGraphics()) return 1;

    ApplyWindowTheme();
    ShowWindow(hwnd_, SW_SHOW);
    UpdateWindow(hwnd_);

    renderer_.SetDarkScene(dark_scene_);
    renderer_.SetPrismMode(false);
    renderer_.SetAlwaysShowCaret(true);
    renderer_.SetFxPaused(false);
    PushCaretAndState(true);

    if (async_init_configured_) {
        HWND target_hwnd = hwnd_;
        std::wstring dll_dir  = async_dll_dir_;
        std::wstring user_dir = async_user_dir_;
        loader_thread_ = std::thread([this, target_hwnd, dll_dir, user_dir]() {
            engine_.Initialize(dll_dir, user_dir);
            engine_ready_.store(true);
            if (IsWindow(target_hwnd)) {
                PostMessageW(target_hwnd, kMsgEngineReady, 0, 0);
            }
        });
    } else {
        // Kick off an automatic live showcase immediately on launch
        StartAutoDemo();
    }

    auto last_tick = std::chrono::steady_clock::now();
    SetTimer(hwnd_, kFrameTimerId, kFrameIntervalMs, nullptr);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == WM_TIMER && msg.wParam == kFrameTimerId) {
            const auto now = std::chrono::steady_clock::now();
            const float dt = std::chrono::duration<float>(now - last_tick).count();
            last_tick = now;

            if (demo_active_) {
                AdvanceAutoDemo(GetTickCount());
            }

            renderer_.Tick(dt);
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    KillTimer(hwnd_, kFrameTimerId);
    if (loader_thread_.joinable()) {
        loader_thread_.join();
    }
    ShutdownGraphics();
    return 0;
}

bool DemoSandbox::InitGraphics() {
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &d2d_factory_))) return false;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(&dwrite_factory_)))) return false;

    RECT rc{};
    GetClientRect(hwnd_, &rc);
    D2D1_RENDER_TARGET_PROPERTIES rt_props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_UNKNOWN, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f
    );
    D2D1_HWND_RENDER_TARGET_PROPERTIES hwnd_props = D2D1::HwndRenderTargetProperties(
        hwnd_, D2D1::SizeU(std::max<UINT32>(1, rc.right - rc.left), std::max<UINT32>(1, rc.bottom - rc.top))
    );
    if (FAILED(d2d_factory_->CreateHwndRenderTarget(rt_props, hwnd_props, &target_))) return false;
    target_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

    const float s = dpi_scale_;
    dwrite_factory_->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 22.0f * s, L"zh-CN", &fmt_editor_);
    dwrite_factory_->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 13.0f * s, L"zh-CN", &fmt_ui_);
    dwrite_factory_->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 12.0f * s, L"zh-CN", &fmt_hint_);

    if (fmt_editor_) fmt_editor_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    if (fmt_ui_)     fmt_ui_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    if (fmt_hint_)   fmt_hint_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    return true;
}

void DemoSandbox::ShutdownGraphics() {
    SafeRelease(fmt_hint_);
    SafeRelease(fmt_ui_);
    SafeRelease(fmt_editor_);
    SafeRelease(target_);
    SafeRelease(dwrite_factory_);
    SafeRelease(d2d_factory_);
}

void DemoSandbox::ApplyWindowTheme() {
    BOOL dark = dark_scene_ ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd_, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
}

ipc::CaretRect DemoSandbox::ComputeCaretScreenRect() {
    ipc::CaretRect cr{};
    if (!hwnd_ || !dwrite_factory_ || !fmt_editor_) return cr;

    const float s = dpi_scale_;
    const float pad_x = 32.0f * s;
    const float line_y = (active_line_ == 0) ? (76.0f * s) : (124.0f * s);
    const float line_h = 28.0f * s;

    const auto snap = engine_ready_.load() ? engine_.GetSnapshot() : ipc::UiStateSnapshot{};
    const std::wstring combined = lines_[active_line_] + snap.preedit;

    float caret_offset_x = 0.0f;
    if (!combined.empty()) {
        IDWriteTextLayout* layout = nullptr;
        if (SUCCEEDED(dwrite_factory_->CreateTextLayout(
            combined.c_str(), static_cast<UINT32>(combined.size()), fmt_editor_, 4000.0f, 100.0f, &layout))) {
            FLOAT px = 0.0f, py = 0.0f;
            DWRITE_HIT_TEST_METRICS htm{};
            if (SUCCEEDED(layout->HitTestTextPosition(static_cast<UINT32>(combined.size()), FALSE, &px, &py, &htm))) {
                caret_offset_x = px;
            }
            SafeRelease(layout);
        }
    }

    POINT pt{static_cast<LONG>(pad_x + caret_offset_x), static_cast<LONG>(line_y)};
    ClientToScreen(hwnd_, &pt);

    cr.left   = pt.x;
    cr.top    = pt.y;
    cr.right  = pt.x + static_cast<int32_t>(2.0f * s);
    cr.bottom = pt.y + static_cast<int32_t>(line_h);
    cr.valid  = true;
    return cr;
}

void DemoSandbox::PushCaretAndState(bool snap) {
    ipc::UiStateSnapshot state{};
    if (engine_ready_.load()) {
        state = engine_.GetSnapshot();
    }
    state.caret = ComputeCaretScreenRect();
    state.fx_paused = false;

    renderer_.UpdateState(state);
    if (snap) {
        renderer_.SnapCaret(state.caret);
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void DemoSandbox::StartAutoDemo() {
    if (!engine_ready_.load()) return;
    demo_active_   = true;
    demo_start_ms_ = GetTickCount();
    demo_cursor_   = 0;
    demo_steps_.clear();

    engine_.SetMode(true);
    engine_.Reset();
    lines_ = {L"", L""};
    active_line_ = 0;

    DWORD t = 220;
    const wchar_t* py1 = L"laowulaowu";
    for (const wchar_t* p = py1; *p; ++p) {
        demo_steps_.push_back({t, DemoOp::TypeChar, *p, L""});
        t += 70;
    }
    t += 220;
    demo_steps_.push_back({t, DemoOp::CommitWord, 0, L"老吴老吴"});
    t += 360;
    for (int i = 0; i < 4; ++i) {
        demo_steps_.push_back({t, DemoOp::Backspace, 0, L""});
        t += 82;
    }
    t += 240;
    demo_steps_.push_back({t, DemoOp::SwitchLine2, 0, L"老吴老吴"});
    t += 280;
    const wchar_t* py2 = L"liuguang";
    for (const wchar_t* p = py2; *p; ++p) {
        demo_steps_.push_back({t, DemoOp::TypeChar, *p, L""});
        t += 74;
    }

    PushCaretAndState(true);
}

void DemoSandbox::StopAutoDemo() {
    demo_active_ = false;
}

void DemoSandbox::AdvanceAutoDemo(DWORD now_ms) {
    const DWORD elapsed = now_ms - demo_start_ms_;
    bool changed = false;

    while (demo_cursor_ < demo_steps_.size() && elapsed >= demo_steps_[demo_cursor_].at_ms) {
        const auto& step = demo_steps_[demo_cursor_++];
        switch (step.op) {
            case DemoOp::TypeChar: {
                ipc::KeyEventPayload k{};
                k.vk_code     = static_cast<uint32_t>(step.ch >= L'a' && step.ch <= L'z' ? (step.ch - L'a' + 'A') : step.ch);
                k.is_key_down = true;
                engine_.ProcessKey(k);
                break;
            }
            case DemoOp::CommitWord:
                engine_.Reset();
                lines_[active_line_] += step.word;
                break;
            case DemoOp::Backspace:
                if (!lines_[active_line_].empty()) {
                    lines_[active_line_].pop_back();
                }
                break;
            case DemoOp::SwitchLine2:
                lines_[0]    = step.word;
                active_line_ = 1;
                lines_[1].clear();
                break;
            case DemoOp::ResetAndOpen:
                engine_.Reset();
                break;
        }
        changed = true;
    }

    if (changed) {
        PushCaretAndState(false);
    }
    if (demo_cursor_ >= demo_steps_.size()) {
        demo_active_ = false;
    }
}

void DemoSandbox::CycleTrailPreset() {
    trail_preset_idx_ = (trail_preset_idx_ + 1) % static_cast<int>(std::size(kTrailPresets));
    const auto& p = kTrailPresets[trail_preset_idx_];
    ui::SmearParams sp{};
    sp.lead_stiffness  = p.lead;
    sp.trail_stiffness = p.trail;
    sp.skew            = p.skew;
    renderer_.SetSmearParams(sp);
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void DemoSandbox::ToggleFlowMode() {
    renderer_.SetPrismMode(!renderer_.IsPrismMode());
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void DemoSandbox::ToggleScene() {
    dark_scene_ = !dark_scene_;
    renderer_.SetDarkScene(dark_scene_);
    ApplyWindowTheme();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void DemoSandbox::Paint() {
    if (!target_) return;

    RECT rc{};
    GetClientRect(hwnd_, &rc);
    const float w = static_cast<float>(rc.right - rc.left);
    const float h = static_cast<float>(rc.bottom - rc.top);
    const float s = dpi_scale_;

    target_->BeginDraw();

    const D2D1_COLOR_F bg = dark_scene_
        ? D2D1::ColorF(15.0f / 255.0f, 17.0f / 255.0f, 26.0f / 255.0f, 1.0f)
        : D2D1::ColorF(247.0f / 255.0f, 248.0f / 255.0f, 252.0f / 255.0f, 1.0f);
    const D2D1_COLOR_F line_bg = dark_scene_
        ? D2D1::ColorF(129.0f / 255.0f, 140.0f / 255.0f, 248.0f / 255.0f, 0.045f)
        : D2D1::ColorF(99.0f / 255.0f, 102.0f / 255.0f, 241.0f / 255.0f, 0.045f);
    const D2D1_COLOR_F divider = dark_scene_
        ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.08f)
        : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.08f);
    const D2D1_COLOR_F text_main = dark_scene_
        ? D2D1::ColorF(238.0f / 255.0f, 240.0f / 255.0f, 248.0f / 255.0f, 0.96f)
        : D2D1::ColorF(30.0f / 255.0f, 32.0f / 255.0f, 48.0f / 255.0f, 0.96f);
    const D2D1_COLOR_F text_muted = dark_scene_
        ? D2D1::ColorF(203.0f / 255.0f, 213.0f / 255.0f, 225.0f / 255.0f, 0.58f)
        : D2D1::ColorF(51.0f / 255.0f, 65.0f / 255.0f, 85.0f / 255.0f, 0.62f);
    const D2D1_COLOR_F accent = dark_scene_
        ? D2D1::ColorF(129.0f / 255.0f, 140.0f / 255.0f, 248.0f / 255.0f, 0.95f)
        : D2D1::ColorF(79.0f / 255.0f, 70.0f / 255.0f, 229.0f / 255.0f, 0.95f);

    target_->Clear(bg);

    ID2D1SolidColorBrush* brush = nullptr;
    if (SUCCEEDED(target_->CreateSolidColorBrush(text_main, &brush))) {
        const bool ready = engine_ready_.load();
        const auto snap = ready ? engine_.GetSnapshot() : ipc::UiStateSnapshot{};

        // Header bar
        const std::wstring mode_str  = snap.is_chinese ? L"中" : L"EN";
        const std::wstring flow_str  = renderer_.IsPrismMode() ? L"幻彩蓝紫" : L"蓝紫柔光";
        const std::wstring scene_str = ready
            ? (engine_.EngineDisplayName() + (dark_scene_ ? L" · 深色" : L" · 浅色"))
            : L"正在加载雾凇拼音词库...";
        const std::wstring header_r  = L"模式: " + mode_str + L"   |   拖尾: " + kTrailPresets[trail_preset_idx_].label + L"   |   流光: " + flow_str;

        brush->SetColor(accent);
        target_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(30.0f * s, 30.0f * s), 3.5f * s, 3.5f * s), brush);

        brush->SetColor(text_muted);
        target_->DrawTextW(scene_str.c_str(), static_cast<UINT32>(scene_str.size()), fmt_ui_, D2D1::RectF(42.0f * s, 21.0f * s, 390.0f * s, 44.0f * s), brush);
        target_->DrawTextW(header_r.c_str(), static_cast<UINT32>(header_r.size()), fmt_ui_, D2D1::RectF(w - 370.0f * s, 21.0f * s, w - 28.0f * s, 44.0f * s), brush);

        brush->SetColor(divider);
        target_->DrawLine(D2D1::Point2F(24.0f * s, 52.0f * s), D2D1::Point2F(w - 24.0f * s, 52.0f * s), brush, 1.0f);

        // Two-line editor highlight & text
        const float line_ys[2] = {76.0f * s, 124.0f * s};
        for (int i = 0; i < 2; ++i) {
            if (i == active_line_) {
                brush->SetColor(line_bg);
                target_->FillRectangle(D2D1::RectF(24.0f * s, line_ys[i] - 4.0f * s, w - 24.0f * s, line_ys[i] + 34.0f * s), brush);
            }

            brush->SetColor(text_main);
            target_->DrawTextW(lines_[i].c_str(), static_cast<UINT32>(lines_[i].size()), fmt_editor_, D2D1::RectF(32.0f * s, line_ys[i], w - 32.0f * s, line_ys[i] + 34.0f * s), brush);

            if (i == active_line_ && !snap.preedit.empty()) {
                IDWriteTextLayout* layout = nullptr;
                float prefix_w = 0.0f;
                if (!lines_[i].empty() && SUCCEEDED(dwrite_factory_->CreateTextLayout(lines_[i].c_str(), static_cast<UINT32>(lines_[i].size()), fmt_editor_, 4000.0f, 100.0f, &layout))) {
                    FLOAT px = 0.0f, py = 0.0f;
                    DWRITE_HIT_TEST_METRICS htm{};
                    if (SUCCEEDED(layout->HitTestTextPosition(static_cast<UINT32>(lines_[i].size()), FALSE, &px, &py, &htm))) {
                        prefix_w = px;
                    }
                    SafeRelease(layout);
                }

                const float pre_x = 32.0f * s + prefix_w;
                float pre_w = 0.0f;
                if (SUCCEEDED(dwrite_factory_->CreateTextLayout(snap.preedit.c_str(), static_cast<UINT32>(snap.preedit.size()), fmt_editor_, 4000.0f, 100.0f, &layout))) {
                    DWRITE_TEXT_METRICS tm{};
                    if (SUCCEEDED(layout->GetMetrics(&tm))) {
                        pre_w = tm.widthIncludingTrailingWhitespace;
                    }
                    SafeRelease(layout);
                }

                brush->SetColor(text_main);
                target_->DrawTextW(snap.preedit.c_str(), static_cast<UINT32>(snap.preedit.size()), fmt_editor_, D2D1::RectF(pre_x, line_ys[i], w - 32.0f * s, line_ys[i] + 34.0f * s), brush);

                brush->SetColor(accent);
                target_->DrawLine(D2D1::Point2F(pre_x, line_ys[i] + 28.0f * s), D2D1::Point2F(pre_x + pre_w, line_ys[i] + 28.0f * s), brush, 1.2f * s);
            }
        }

        // Bottom hotkey legend
        brush->SetColor(divider);
        target_->DrawLine(D2D1::Point2F(24.0f * s, h - 42.0f * s), D2D1::Point2F(w - 24.0f * s, h - 42.0f * s), brush, 1.0f);

        const std::wstring hint = L"支持整句/中英混输/翻页(- = PgUp PgDn)  |  Shift 切中英  |  Enter 换行  |  F2 拖尾  |  F3 流光  |  F4 深浅  |  F5 重播";
        brush->SetColor(text_muted);
        target_->DrawTextW(hint.c_str(), static_cast<UINT32>(hint.size()), fmt_hint_, D2D1::RectF(28.0f * s, h - 30.0f * s, w - 24.0f * s, h - 6.0f * s), brush);

        SafeRelease(brush);
    }

    target_->EndDraw();
}

LRESULT DemoSandbox::HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case kMsgEngineReady: {
            InvalidateRect(hwnd_, nullptr, FALSE);
            StartAutoDemo();
            return 0;
        }
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            BeginPaint(hwnd_, &ps);
            Paint();
            EndPaint(hwnd_, &ps);
            return 0;
        }
        case WM_MOVE:
        case WM_SIZE: {
            if (target_ && msg == WM_SIZE) {
                RECT rc{};
                GetClientRect(hwnd_, &rc);
                target_->Resize(D2D1::SizeU(std::max<UINT32>(1, rc.right - rc.left), std::max<UINT32>(1, rc.bottom - rc.top)));
            }
            PushCaretAndState(true);
            return 0;
        }
        case WM_ACTIVATE: {
            if (LOWORD(wp) == WA_INACTIVE) {
                renderer_.SetFxPaused(true);
            } else {
                renderer_.SetFxPaused(false);
                PushCaretAndState(true);
            }
            return 0;
        }
        case WM_KEYDOWN: {
            if (wp == VK_SHIFT) {
                shift_down_ = true;
                shift_combo_used_ = false;
                return 0;
            }
            if (shift_down_) {
                shift_combo_used_ = true;
            }

            if (wp == VK_F2) { CycleTrailPreset(); return 0; }
            if (wp == VK_F3) { ToggleFlowMode(); return 0; }
            if (wp == VK_F4) { ToggleScene(); return 0; }
            if (wp == VK_F5) { StartAutoDemo(); return 0; }

            if (!engine_ready_.load()) return 0;
            StopAutoDemo();

            if (wp == VK_CAPITAL) {
                engine_.ToggleMode();
                PushCaretAndState(false);
                return 0;
            }

            if (wp == VK_SPACE && (GetKeyState(VK_CONTROL) & 0x8000)) {
                engine_.ToggleMode();
                PushCaretAndState(false);
                return 0;
            }

            const auto snap_before = engine_.GetSnapshot();
            if (snap_before.is_chinese) {
                uint32_t mods = 0;
                if (GetKeyState(VK_SHIFT) & 0x8000)   mods |= 1u;
                if (GetKeyState(VK_CONTROL) & 0x8000) mods |= 2u;
                if (GetKeyState(VK_MENU) & 0x8000)    mods |= 4u;

                ipc::KeyEventPayload k{};
                k.vk_code     = static_cast<uint32_t>(wp);
                k.modifiers   = mods;
                k.is_key_down = true;
                const auto res = engine_.ProcessKey(k);
                if (res == engine::KeyProcessResult::Committed) {
                    const auto after = engine_.GetSnapshot();
                    lines_[active_line_] += after.committed_text;
                    if (lines_[active_line_].size() > 36) {
                        lines_[active_line_] = lines_[active_line_].substr(lines_[active_line_].size() - 22);
                    }
                    PushCaretAndState(false);
                    return 0;
                }
                if (res == engine::KeyProcessResult::Handled) {
                    PushCaretAndState(false);
                    return 0;
                }
            }

            if (wp == VK_BACK) {
                if (!lines_[active_line_].empty()) {
                    lines_[active_line_].pop_back();
                } else if (active_line_ == 1) {
                    active_line_ = 0;
                }
                PushCaretAndState(false);
                return 0;
            }

            if (wp == VK_RETURN) {
                engine_.ClearContext();
                active_line_ = (active_line_ == 0) ? 1 : 0;
                PushCaretAndState(false);
                return 0;
            }

            return 0;
        }
        case WM_KEYUP: {
            if (wp == VK_SHIFT) {
                if (shift_down_ && !shift_combo_used_ && engine_ready_.load()) {
                    StopAutoDemo();
                    engine_.ToggleMode();
                    PushCaretAndState(false);
                }
                shift_down_ = false;
                shift_combo_used_ = false;
                return 0;
            }
            return 0;
        }
        case WM_CHAR: {
            if (demo_active_ || !engine_ready_.load()) return 0;
            const auto snap = engine_.GetSnapshot();
            if (!snap.is_chinese && wp >= 0x20 && wp <= 0x7E) {
                lines_[active_line_].push_back(static_cast<wchar_t>(wp));
                if (lines_[active_line_].size() > 36) {
                    lines_[active_line_] = lines_[active_line_].substr(lines_[active_line_].size() - 20);
                }
                PushCaretAndState(false);
                return 0;
            }
            return 0;
        }
        case WM_DESTROY:
            renderer_.SetFxPaused(true);
            PostQuitMessage(0);
            return 0;
        default:
            return DefWindowProcW(hwnd_, msg, wp, lp);
    }
}

} // namespace liuguang::server
