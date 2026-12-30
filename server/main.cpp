#include <windows.h>
#include <objbase.h>
#include <shellapi.h>
#include <atomic>
#include <chrono>
#include <cstring>
#include <mutex>
#include <string>

#include "engine/rime_engine.hpp"
#include "server/app_watcher.hpp"
#include "server/config_manager.hpp"
#include "server/demo_sandbox.hpp"
#include "server/ipc_server.hpp"
#include "server/ui/d2d_renderer.hpp"

namespace {

constexpr UINT_PTR kTickTimerId    = 1;
constexpr UINT_PTR kPollTimerId    = 2;
constexpr UINT     kTickIntervalMs = 16;  // ~60fps base loop
constexpr UINT     kPollIntervalMs = 250; // Foreground app & GameGuard polling
constexpr UINT     kTrayMsgId      = WM_APP + 101;
constexpr UINT     kMsgSyncUi      = WM_APP + 102;

constexpr UINT kMenuIdStatus     = 1001;
constexpr UINT kMenuIdThemeAuto  = 1010;
constexpr UINT kMenuIdThemeDark  = 1011;
constexpr UINT kMenuIdThemeLight = 1012;
constexpr UINT kMenuIdFlowToggle = 1013;
constexpr UINT kMenuIdOpenDemo   = 1002;
constexpr UINT kMenuIdOpenCfg    = 1003;
constexpr UINT kMenuIdExit       = 1004;

constexpr const wchar_t* kTrayClassName = L"LiuguangIME_TrayHost";

enum class ThemeMode {
    Auto,
    ForceDark,
    ForceLight
};

struct DaemonState {
    liuguang::server::AppConfig cfg{};
    liuguang::engine::RimeEngine* engine = nullptr;
    liuguang::ui::D2DRenderer* renderer  = nullptr;
    liuguang::server::AppWatcher* watcher = nullptr;
    HWND tray_hwnd = nullptr;
    HWND last_fg_hwnd = nullptr;

    std::mutex state_mutex;
    liuguang::ipc::UiStateSnapshot latest_snapshot{};
    liuguang::ipc::CaretRect       latest_caret{};
    std::atomic<bool>              game_guard_active{false};
    std::atomic<bool>              host_has_focus{false};
    std::atomic<bool>              any_key_while_shift{false};
    size_t                         last_preedit_len = 0;

    ThemeMode    theme_mode = ThemeMode::Auto;
    int          theme_poll_counter = 0;
    std::wstring last_status_label = L"流光蓝紫 · 就绪";
    NOTIFYICONDATAW nid{};
    bool tray_added = false;
};

DaemonState* g_daemon = nullptr;

std::wstring GetExePath() {
    wchar_t buf[MAX_PATH * 2]{};
    const DWORD len = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
    return (len > 0) ? std::wstring(buf, len) : L"";
}

std::wstring GetExeDir() {
    const std::wstring exe = GetExePath();
    const size_t pos = exe.find_last_of(L"\\/");
    return (pos != std::wstring::npos) ? exe.substr(0, pos) : L".";
}

bool ShouldEatKey(uint32_t vk, uint32_t mods, bool is_chinese, bool is_composing) {
    const bool ctrl = (mods & 2u) != 0;
    const bool alt  = (mods & 4u) != 0;
    const bool win  = (mods & 8u) != 0;
    if (alt || win) return false;

    if (ctrl && vk == VK_SPACE) return true;
    if (vk == VK_CAPITAL) return true;

    if (!is_chinese) return false;

    if (ctrl) {
        return (is_composing && vk == VK_DELETE);
    }

    if (vk >= 'A' && vk <= 'Z') return true;

    if (!is_composing) return false;

    if (vk == VK_BACK || vk == VK_ESCAPE || vk == VK_SPACE || vk == VK_RETURN ||
        vk == VK_LEFT || vk == VK_RIGHT || vk == VK_UP || vk == VK_DOWN ||
        vk == VK_TAB || vk == VK_PRIOR || vk == VK_NEXT ||
        vk == VK_OEM_MINUS || vk == VK_OEM_PLUS ||
        (vk >= '1' && vk <= '9')) {
        return true;
    }
    return false;
}

liuguang::ipc::PipeResponse HandleIpcRequest(const liuguang::ipc::PipeRequest& req) {
    liuguang::ipc::PipeResponse resp{};
    if (!g_daemon || !g_daemon->engine) return resp;

    const bool gg = g_daemon->game_guard_active.load();
    resp.is_game_guard = gg;

    if (gg) {
        resp.eaten = false;
        resp.is_chinese = false;
        resp.is_composing = false;
        return resp;
    }

    std::lock_guard<std::mutex> lock(g_daemon->state_mutex);
    const bool is_shift_vk = (req.vk_code == VK_SHIFT || req.vk_code == VK_LSHIFT || req.vk_code == VK_RSHIFT);

    switch (req.type) {
        case liuguang::ipc::MessageType::TestKeyDown: {
            if ((req.modifiers & 1u) && !is_shift_vk) {
                g_daemon->any_key_while_shift.store(true);
            }
            if (req.caret.valid) {
                g_daemon->latest_caret = req.caret;
            }
            g_daemon->host_has_focus.store(true);
            const auto snap = g_daemon->engine->GetSnapshot();
            resp.is_chinese   = snap.is_chinese;
            resp.is_composing = snap.is_composing;
            resp.eaten        = ShouldEatKey(req.vk_code, req.modifiers, snap.is_chinese, snap.is_composing);
            return resp;
        }
        case liuguang::ipc::MessageType::ToggleMode: {
            if (req.caret.valid) {
                g_daemon->latest_caret = req.caret;
            }
            g_daemon->engine->ToggleMode();
            auto snap = g_daemon->engine->GetSnapshot();
            snap.caret = g_daemon->latest_caret;
            g_daemon->latest_snapshot = snap;
            g_daemon->last_preedit_len = snap.preedit.size();
            resp.is_chinese   = snap.is_chinese;
            resp.is_composing = snap.is_composing;
            resp.eaten        = true;
            if (g_daemon->tray_hwnd) PostMessageW(g_daemon->tray_hwnd, kMsgSyncUi, 0, 0);
            return resp;
        }
        case liuguang::ipc::MessageType::KeyDown: {
            if ((req.modifiers & 1u) && !is_shift_vk) {
                g_daemon->any_key_while_shift.store(true);
            }
            const bool ctrl = (req.modifiers & 2u) != 0;
            if (req.vk_code == VK_CAPITAL || (ctrl && req.vk_code == VK_SPACE)) {
                if (req.caret.valid) {
                    g_daemon->latest_caret = req.caret;
                }
                g_daemon->engine->ToggleMode();
                auto snap = g_daemon->engine->GetSnapshot();
                snap.caret = g_daemon->latest_caret;
                g_daemon->latest_snapshot = snap;
                g_daemon->last_preedit_len = snap.preedit.size();
                resp.is_chinese   = snap.is_chinese;
                resp.is_composing = snap.is_composing;
                resp.eaten        = true;
                if (g_daemon->tray_hwnd) PostMessageW(g_daemon->tray_hwnd, kMsgSyncUi, 0, 0);
                return resp;
            }

            const size_t prev_pre_len = g_daemon->last_preedit_len;
            const auto prev_caret     = g_daemon->latest_caret;

            liuguang::ipc::KeyEventPayload k{};
            k.vk_code     = req.vk_code;
            k.modifiers   = req.modifiers;
            k.is_key_down = true;
            k.pid         = req.pid;

            const auto res = g_daemon->engine->ProcessKey(k);
            if (req.vk_code == VK_RETURN && res == liuguang::engine::KeyProcessResult::NotHandled) {
                g_daemon->engine->ClearContext();
            }
            auto snap = g_daemon->engine->GetSnapshot();
            g_daemon->last_preedit_len = snap.preedit.size();

            if (req.caret.valid) {
                auto chosen = req.caret;
                // While composing and growing, never let a stale smaller right edge yank the tip backward
                if (snap.is_composing && prev_caret.valid &&
                    chosen.left == prev_caret.left &&
                    snap.preedit.size() > prev_pre_len &&
                    chosen.right < prev_caret.right) {
                    chosen.right = prev_caret.right;
                }
                g_daemon->latest_caret = chosen;
            }

            snap.caret = g_daemon->latest_caret;
            g_daemon->latest_snapshot = snap;
            g_daemon->host_has_focus.store(true);

            resp.eaten          = (res != liuguang::engine::KeyProcessResult::NotHandled);
            resp.is_chinese     = snap.is_chinese;
            resp.is_composing   = snap.is_composing;
            resp.committed_text = snap.committed_text;
            resp.preedit        = snap.preedit;

            if (g_daemon->tray_hwnd) PostMessageW(g_daemon->tray_hwnd, kMsgSyncUi, 0, 0);
            return resp;
        }
        case liuguang::ipc::MessageType::CaretUpdate: {
            g_daemon->host_has_focus.store(true);
            if (req.caret.valid) {
                const bool stale_regression =
                    g_daemon->latest_snapshot.is_composing &&
                    g_daemon->latest_caret.valid &&
                    req.caret.left == g_daemon->latest_caret.left &&
                    req.caret.right < g_daemon->latest_caret.right &&
                    g_daemon->latest_snapshot.preedit.size() >= g_daemon->last_preedit_len;
                if (!stale_regression) {
                    g_daemon->latest_caret = req.caret;
                    g_daemon->latest_snapshot.caret = g_daemon->latest_caret;
                    if (g_daemon->tray_hwnd) PostMessageW(g_daemon->tray_hwnd, kMsgSyncUi, 0, 0);
                }
            }
            resp.eaten = true;
            return resp;
        }
        case liuguang::ipc::MessageType::FocusChange: {
            g_daemon->host_has_focus.store(req.has_focus != 0);
            if (req.has_focus == 0) {
                g_daemon->engine->Reset();
                g_daemon->engine->ClearContext();
                g_daemon->latest_snapshot = g_daemon->engine->GetSnapshot();
                g_daemon->last_preedit_len = 0;
            }
            if (g_daemon->tray_hwnd) PostMessageW(g_daemon->tray_hwnd, kMsgSyncUi, 0, 0);
            resp.eaten = true;
            return resp;
        }
        default:
            return resp;
    }
}

void ShowTrayMenu(HWND hwnd) {
    if (!g_daemon) return;
    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    AppendMenuW(menu, MF_STRING | MF_DISABLED | MF_GRAYED, kMenuIdStatus, g_daemon->last_status_label.c_str());
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    AppendMenuW(menu, MF_STRING | (g_daemon->theme_mode == ThemeMode::Auto ? MF_CHECKED : 0), kMenuIdThemeAuto, L"主题：自动识别深浅色");
    AppendMenuW(menu, MF_STRING | (g_daemon->theme_mode == ThemeMode::ForceDark ? MF_CHECKED : 0), kMenuIdThemeDark, L"主题：固定深色");
    AppendMenuW(menu, MF_STRING | (g_daemon->theme_mode == ThemeMode::ForceLight ? MF_CHECKED : 0), kMenuIdThemeLight, L"主题：固定浅色");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    const bool prism = g_daemon->renderer && g_daemon->renderer->IsPrismMode();
    AppendMenuW(menu, MF_STRING, kMenuIdFlowToggle, prism ? L"流光：切换为 蓝紫柔光" : L"流光：切换为 幻彩蓝紫");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    AppendMenuW(menu, MF_STRING, kMenuIdOpenDemo, L"打开交互测试窗");
    AppendMenuW(menu, MF_STRING, kMenuIdOpenCfg, L"打开配置文件 (default_config.json)");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kMenuIdExit, L"退出流光蓝紫");

    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, hwnd, nullptr);
    DestroyMenu(menu);
}

LRESULT CALLBACK TrayWindowProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == kMsgSyncUi && g_daemon && g_daemon->renderer) {
        liuguang::ipc::UiStateSnapshot snap;
        {
            std::lock_guard<std::mutex> lock(g_daemon->state_mutex);
            snap = g_daemon->latest_snapshot;
        }
        const bool paused = g_daemon->game_guard_active.load() || !g_daemon->host_has_focus.load();
        g_daemon->renderer->SetFxPaused(paused);
        g_daemon->renderer->UpdateState(snap);
        return 0;
    }

    if (msg == kTrayMsgId) {
        if (lp == WM_RBUTTONUP || lp == WM_CONTEXTMENU) {
            ShowTrayMenu(hwnd);
        } else if (lp == WM_LBUTTONDBLCLK) {
            const std::wstring exe = GetExePath();
            ShellExecuteW(hwnd, L"open", exe.c_str(), L"--demo", GetExeDir().c_str(), SW_SHOW);
        }
        return 0;
    }

    if (msg == WM_COMMAND && g_daemon) {
        switch (LOWORD(wp)) {
            case kMenuIdThemeAuto:
                g_daemon->theme_mode = ThemeMode::Auto;
                g_daemon->theme_poll_counter = 0;
                return 0;
            case kMenuIdThemeDark:
                g_daemon->theme_mode = ThemeMode::ForceDark;
                if (g_daemon->renderer) g_daemon->renderer->SetDarkScene(true);
                return 0;
            case kMenuIdThemeLight:
                g_daemon->theme_mode = ThemeMode::ForceLight;
                if (g_daemon->renderer) g_daemon->renderer->SetDarkScene(false);
                return 0;
            case kMenuIdFlowToggle:
                if (g_daemon->renderer) g_daemon->renderer->SetPrismMode(!g_daemon->renderer->IsPrismMode());
                return 0;
            case kMenuIdOpenDemo: {
                const std::wstring exe = GetExePath();
                ShellExecuteW(hwnd, L"open", exe.c_str(), L"--demo", GetExeDir().c_str(), SW_SHOW);
                return 0;
            }
            case kMenuIdOpenCfg: {
                const std::wstring cfg_path = GetExeDir() + L"\\config\\default_config.json";
                ShellExecuteW(hwnd, L"open", cfg_path.c_str(), nullptr, nullptr, SW_SHOW);
                return 0;
            }
            case kMenuIdExit:
                PostQuitMessage(0);
                return 0;
            default:
                break;
        }
    }

    if (msg == WM_DESTROY) {
        PostQuitMessage(0);
        return 0;
    }

    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR lpCmdLine, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    const bool demo_mode = (lpCmdLine && wcsstr(lpCmdLine, L"--demo") != nullptr);

    liuguang::server::ConfigManager config_mgr;
    const std::wstring cfg_path = GetExeDir() + L"\\config\\default_config.json";
    if (!config_mgr.Load(cfg_path)) {
        config_mgr.Load(L"config\\default_config.json");
    }
    const auto& cfg = config_mgr.Get();

    liuguang::engine::RimeEngine engine;

    liuguang::ui::D2DRenderer renderer;
    liuguang::ui::SmearParams smear{};
    smear.lead_stiffness  = cfg.lead_stiffness;
    smear.trail_stiffness = cfg.trail_stiffness;
    smear.skew            = cfg.skew;
    smear.flow_speed      = cfg.flow_speed;
    renderer.ConfigureStyle(cfg.left_border_px, cfg.bottom_border_px, cfg.flow_speed, smear);
    renderer.Initialize(hInstance);

    if (demo_mode) {
        liuguang::server::DemoSandbox sandbox(engine, renderer);
        sandbox.ConfigureAsyncEngineInit(cfg.rime_dll_dir, cfg.rime_user_dir);
        const int exit_code = sandbox.Run(hInstance);
        renderer.Shutdown();
        engine.Shutdown();
        CoUninitialize();
        return exit_code;
    }

    // Single-instance guard for background daemon
    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\LiuguangIME_Server");
    if (!mutex || GetLastError() == ERROR_ALREADY_EXISTS) {
        if (mutex) CloseHandle(mutex);
        renderer.Shutdown();
        engine.Shutdown();
        CoUninitialize();
        return 0;
    }

    engine.Initialize(cfg.rime_dll_dir, cfg.rime_user_dir);

    liuguang::server::AppWatcher watcher;
    DaemonState daemon{};
    daemon.cfg      = cfg;
    daemon.engine   = &engine;
    daemon.renderer = &renderer;
    daemon.watcher  = &watcher;
    if (cfg.theme_mode == L"dark") {
        daemon.theme_mode = ThemeMode::ForceDark;
        renderer.SetDarkScene(true);
    } else if (cfg.theme_mode == L"light") {
        daemon.theme_mode = ThemeMode::ForceLight;
        renderer.SetDarkScene(false);
    } else {
        daemon.theme_mode = ThemeMode::Auto;
    }
    g_daemon = &daemon;

    WNDCLASSEXW wc{};
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = TrayWindowProc;
    wc.hInstance     = hInstance;
    wc.lpszClassName = kTrayClassName;
    RegisterClassExW(&wc);

    HWND tray_hwnd = CreateWindowExW(0, kTrayClassName, L"LiuguangIME Daemon", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, hInstance, nullptr);
    daemon.tray_hwnd = tray_hwnd;
    if (tray_hwnd) {
        daemon.nid.cbSize           = sizeof(daemon.nid);
        daemon.nid.hWnd             = tray_hwnd;
        daemon.nid.uID              = 1;
        daemon.nid.uFlags           = NIF_MESSAGE | NIF_ICON | NIF_TIP;
        daemon.nid.uCallbackMessage = kTrayMsgId;
        daemon.nid.hIcon            = LoadIconW(nullptr, IDI_APPLICATION);
        wcscpy_s(daemon.nid.szTip, L"流光蓝紫 · 后台服务");
        daemon.tray_added = (Shell_NotifyIconW(NIM_ADD, &daemon.nid) != FALSE);
    }

    liuguang::server::IpcServer ipc_server;
    ipc_server.Start(HandleIpcRequest);

    auto last_tick = std::chrono::steady_clock::now();
    auto shift_down_time = last_tick;
    bool shift_prev = false;
    bool shift_interrupted = false;
    liuguang::ipc::CaretRect last_gui_caret{};
    SetTimer(tray_hwnd, kTickTimerId, kTickIntervalMs, nullptr);
    SetTimer(tray_hwnd, kPollTimerId, kPollIntervalMs, nullptr);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == WM_TIMER) {
            if (msg.wParam == kTickTimerId) {
                const auto now = std::chrono::steady_clock::now();
                const float dt = std::chrono::duration<float>(now - last_tick).count();
                last_tick = now;

                // Non-hooking solo Shift tap toggle (works in Antigravity, QQ, WeChat, Edge, Chrome, Notepad!)
                if (cfg.toggle_shift && daemon.host_has_focus.load() && !daemon.game_guard_active.load()) {
                    const bool shift_now = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
                    if (!shift_prev && shift_now) {
                        shift_down_time = now;
                        shift_interrupted = false;
                        daemon.any_key_while_shift.store(false);
                    } else if (shift_now) {
                        if (daemon.any_key_while_shift.load() ||
                            (GetAsyncKeyState(VK_CONTROL) & 0x8000) ||
                            (GetAsyncKeyState(VK_MENU) & 0x8000) ||
                            (GetAsyncKeyState(VK_LBUTTON) & 0x8000) ||
                            (GetAsyncKeyState(VK_RBUTTON) & 0x8000)) {
                            shift_interrupted = true;
                        }
                    } else if (shift_prev && !shift_now) {
                        const auto held_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - shift_down_time).count();
                        if (!shift_interrupted && held_ms < 450) {
                            liuguang::ipc::UiStateSnapshot snap;
                            {
                                std::lock_guard<std::mutex> lock(daemon.state_mutex);
                                engine.ToggleMode();
                                snap = engine.GetSnapshot();
                                snap.caret = daemon.latest_caret;
                                daemon.latest_snapshot = snap;
                                daemon.last_preedit_len = snap.preedit.size();
                            }
                            renderer.UpdateState(snap);
                        }
                    }
                    shift_prev = shift_now;
                } else {
                    shift_prev = false;
                    shift_interrupted = false;
                }

                // 60Hz cross-process OS caret sync
                if (daemon.host_has_focus.load() && !daemon.game_guard_active.load()) {
                    GUITHREADINFO gti{};
                    gti.cbSize = sizeof(gti);
                    if (GetGUIThreadInfo(0, &gti) && gti.hwndCaret && gti.rcCaret.bottom > gti.rcCaret.top) {
                        POINT pt_tl{gti.rcCaret.left, gti.rcCaret.top};
                        POINT pt_br{gti.rcCaret.right, gti.rcCaret.bottom};
                        ClientToScreen(gti.hwndCaret, &pt_tl);
                        ClientToScreen(gti.hwndCaret, &pt_br);
                        if (pt_br.y > pt_tl.y &&
                            (pt_br.x != last_gui_caret.right || pt_tl.y != last_gui_caret.top || !last_gui_caret.valid)) {
                            last_gui_caret.left   = pt_tl.x;
                            last_gui_caret.top    = pt_tl.y;
                            last_gui_caret.right  = pt_br.x;
                            last_gui_caret.bottom = pt_br.y;
                            last_gui_caret.valid  = true;

                            liuguang::ipc::CaretRect merged = last_gui_caret;
                            {
                                std::lock_guard<std::mutex> lock(daemon.state_mutex);
                                if (daemon.latest_snapshot.is_composing && daemon.latest_snapshot.caret.valid) {
                                    merged.left = daemon.latest_snapshot.caret.left;
                                }
                                daemon.latest_caret = merged;
                            }
                            renderer.UpdateCaretRect(merged);
                        }
                    }
                }

                renderer.Tick(dt);
            } else if (msg.wParam == kPollTimerId) {
                const HWND fg = GetForegroundWindow();
                const bool window_changed = (fg != daemon.last_fg_hwnd);
                const auto status = watcher.Poll(cfg);
                if (status.is_game_guard) {
                    daemon.game_guard_active.store(true);
                    {
                        std::lock_guard<std::mutex> lock(daemon.state_mutex);
                        engine.SetMode(false);
                        daemon.latest_snapshot = engine.GetSnapshot();
                        daemon.last_preedit_len = 0;
                    }
                    renderer.SetFxPaused(cfg.pause_fx_in_game);
                    daemon.last_status_label = L"游戏保护直通: " + (status.process_name.empty() ? L"全屏应用" : status.process_name);
                } else {
                    daemon.game_guard_active.store(false);
                    bool mode_changed = false;
                    bool is_zh = true;
                    liuguang::ipc::CaretRect caret_hint{};
                    {
                        std::lock_guard<std::mutex> lock(daemon.state_mutex);
                        if (window_changed) {
                            daemon.last_fg_hwnd = fg;
                            if (status.policy == liuguang::server::AppModePolicy::PreferEnglish) {
                                engine.SetMode(false);
                                mode_changed = true;
                            } else if (status.policy == liuguang::server::AppModePolicy::PreferChinese) {
                                engine.SetMode(true);
                                mode_changed = true;
                            }
                        }
                        if (mode_changed) {
                            daemon.latest_snapshot = engine.GetSnapshot();
                            daemon.last_preedit_len = 0;
                        }
                        is_zh = engine.GetSnapshot().is_chinese;
                        caret_hint = daemon.latest_caret;
                    }

                    // Automatic 3-layer per-window dark/light theme detection
                    if (daemon.theme_mode == ThemeMode::Auto) {
                        if (window_changed || (++daemon.theme_poll_counter >= 2)) {
                            daemon.theme_poll_counter = 0;
                            const bool is_dark = liuguang::server::AppWatcher::DetectWindowIsDark(
                                fg,
                                cfg,
                                status.process_name,
                                renderer.IsDarkScene(),
                                caret_hint.valid ? caret_hint.left : -1,
                                caret_hint.valid ? caret_hint.top : -1
                            );
                            renderer.SetDarkScene(is_dark);
                        }
                    } else if (daemon.theme_mode == ThemeMode::ForceDark) {
                        renderer.SetDarkScene(true);
                    } else {
                        renderer.SetDarkScene(false);
                    }

                    renderer.SetFxPaused(!daemon.host_has_focus.load());
                    const std::wstring mode_tag  = is_zh ? L"中" : L"EN";
                    const std::wstring theme_tag = renderer.IsDarkScene() ? L"深色" : L"浅色";
                    daemon.last_status_label = L"[" + mode_tag + L"] " + engine.EngineDisplayName()
                        + (status.process_name.empty() ? L"" : (L" · " + status.process_name))
                        + L" · " + theme_tag;
                }
            }
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    ipc_server.Stop();

    if (daemon.tray_added) {
        Shell_NotifyIconW(NIM_DELETE, &daemon.nid);
    }
    if (tray_hwnd) {
        DestroyWindow(tray_hwnd);
    }
    g_daemon = nullptr;

    renderer.Shutdown();
    engine.Shutdown();
    ReleaseMutex(mutex);
    CloseHandle(mutex);
    CoUninitialize();
    return 0;
}
