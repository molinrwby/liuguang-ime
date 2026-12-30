#include "server/app_watcher.hpp"

#include <windows.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cwctype>

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif

namespace liuguang::server {

namespace {

std::wstring ToLower(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t ch) {
        return static_cast<wchar_t>(std::towlower(ch));
    });
    return s;
}

} // namespace

std::wstring AppWatcher::GetProcessBaseName(unsigned long pid) {
    if (pid == 0) return L"";

    HANDLE hProcess = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hProcess) return L"";

    wchar_t buffer[MAX_PATH * 2]{};
    DWORD size = static_cast<DWORD>(std::size(buffer));
    std::wstring result;

    if (QueryFullProcessImageNameW(hProcess, 0, buffer, &size)) {
        result.assign(buffer, size);
        const size_t slash = result.find_last_of(L"\\/");
        if (slash != std::wstring::npos) {
            result = result.substr(slash + 1);
        }
    }

    CloseHandle(hProcess);
    return result;
}

bool AppWatcher::IsWindowFullscreen(void* hwnd_ptr) {
    HWND hwnd = static_cast<HWND>(hwnd_ptr);
    if (!hwnd || !IsWindow(hwnd)) return false;

    // 1. Shell notification state check (catches Direct3D exclusive fullscreen & presentations)
    QUERY_USER_NOTIFICATION_STATE quns = QUNS_ACCEPTS_NOTIFICATIONS;
    if (SUCCEEDED(SHQueryUserNotificationState(&quns))) {
        if (quns == QUNS_RUNNING_D3D_FULL_SCREEN || quns == QUNS_BUSY) {
            return true;
        }
    }

    // 2. Borderless fullscreen window rect check (catches modern games)
    wchar_t cls[64]{};
    GetClassNameW(hwnd, cls, 64);
    if (wcscmp(cls, L"Progman") == 0 || wcscmp(cls, L"WorkerW") == 0 || wcscmp(cls, L"Shell_TrayWnd") == 0) {
        return false;
    }
    if (IsZoomed(hwnd) && (GetWindowLongW(hwnd, GWL_STYLE) & WS_CAPTION)) {
        return false;
    }

    RECT wr{};
    if (!GetWindowRect(hwnd, &wr)) return false;

    HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(monitor, &mi)) return false;

    const RECT& mr = mi.rcMonitor;
    return (wr.left <= mr.left && wr.top <= mr.top && wr.right >= mr.right && wr.bottom >= mr.bottom);
}

bool AppWatcher::ContainsCaseInsensitive(const std::vector<std::wstring>& list, const std::wstring& target) {
    const std::wstring low_target = ToLower(target);
    for (const auto& item : list) {
        if (ToLower(item) == low_target) return true;
    }
    return false;
}

ForegroundStatus AppWatcher::Poll(const AppConfig& cfg) const {
    ForegroundStatus status;
    HWND fg = GetForegroundWindow();
    if (!fg) return status;

    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    status.process_name = GetProcessBaseName(pid);

    if (cfg.game_guard_enabled) {
        status.is_fullscreen = cfg.auto_detect_fullscreen && IsWindowFullscreen(fg);
        const bool listed_game = ContainsCaseInsensitive(cfg.extra_game_processes, status.process_name);
        if (status.is_fullscreen || listed_game) {
            status.is_game_guard = true;
            status.policy = AppModePolicy::ForceGamePassthrough;
            return status;
        }
    }

    if (ContainsCaseInsensitive(cfg.default_english_apps, status.process_name)) {
        status.policy = AppModePolicy::PreferEnglish;
    } else if (ContainsCaseInsensitive(cfg.default_chinese_apps, status.process_name)) {
        status.policy = AppModePolicy::PreferChinese;
    }

    return status;
}

bool AppWatcher::DetectWindowIsDark(
    void* hwnd_ptr,
    const AppConfig& cfg,
    const std::wstring& process_name,
    bool prev_is_dark,
    int hint_x,
    int hint_y) {
    // Layer 1: Explicit per-app theme override lists from default_config.json
    if (!process_name.empty()) {
        if (ContainsCaseInsensitive(cfg.dark_apps, process_name))  return true;
        if (ContainsCaseInsensitive(cfg.light_apps, process_name)) return false;
    }

    auto query_dwm_dark = [](HWND hwnd, bool& out_dark) -> bool {
        if (!hwnd || !IsWindow(hwnd)) return false;
        BOOL dark_val = FALSE;
        if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark_val, sizeof(dark_val)))) {
            out_dark = (dark_val != FALSE);
            return true;
        }
        return false;
    };

    auto system_prefers_dark = []() -> bool {
        DWORD val = 0;
        DWORD size = sizeof(val);
        if (RegGetValueW(
                HKEY_CURRENT_USER,
                L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                L"AppsUseLightTheme",
                RRF_RT_REG_DWORD,
                nullptr,
                &val,
                &size) == ERROR_SUCCESS) {
            return (val == 0);
        }
        return true;
    };

    HWND hwnd = static_cast<HWND>(hwnd_ptr);
    RECT wr{};
    if (!hwnd || !IsWindow(hwnd) || !GetWindowRect(hwnd, &wr)) {
        return system_prefers_dark();
    }

    const int w = wr.right - wr.left;
    const int h = wr.bottom - wr.top;
    if (w < 80 || h < 80) {
        bool dwm_dark = prev_is_dark;
        return query_dwm_dark(hwnd, dwm_dark) ? dwm_dark : system_prefers_dark();
    }

    // Layer 2: Single BitBlt capture of a 40x20 patch safely on the input/window background
    constexpr int kPatchW = 40;
    constexpr int kPatchH = 20;
    int px = wr.left + (w / 2) - (kPatchW / 2);
    int py = wr.top + (h / 2) - (kPatchH / 2);

    if (hint_x >= wr.left + 12 && hint_x <= wr.right - 12 &&
        hint_y >= wr.top + 36 && hint_y <= wr.bottom - 12) {
        // Sample safely just left of the caret if room exists, else slightly above
        if (hint_x - (kPatchW + 6) >= wr.left + 12) {
            px = hint_x - (kPatchW + 6);
            py = hint_y;
        } else {
            px = hint_x + 4;
            py = hint_y - (kPatchH + 4);
        }
    }

    const int min_x = wr.left + 12;
    const int max_x = std::max(min_x, static_cast<int>(wr.right - 12 - kPatchW));
    const int min_y = wr.top + 36;
    const int max_y = std::max(min_y, static_cast<int>(wr.bottom - 12 - kPatchH));
    px = std::clamp(px, min_x, max_x);
    py = std::clamp(py, min_y, max_y);

    HDC screen_dc = GetDC(nullptr);
    if (screen_dc) {
        HDC mem_dc = CreateCompatibleDC(screen_dc);
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth       = kPatchW;
        bmi.bmiHeader.biHeight      = -kPatchH; // top-down
        bmi.bmiHeader.biPlanes      = 1;
        bmi.bmiHeader.biBitCount    = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        void* bits = nullptr;
        HBITMAP dib = mem_dc ? CreateDIBSection(mem_dc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
        if (mem_dc && dib && bits) {
            HGDIOBJ old_obj = SelectObject(mem_dc, dib);
            const BOOL blt_ok = BitBlt(mem_dc, 0, 0, kPatchW, kPatchH, screen_dc, px, py, SRCCOPY);
            SelectObject(mem_dc, old_obj);

            if (blt_ok) {
                const uint32_t* pixels = static_cast<const uint32_t*>(bits);
                // 5x5 grid (25 points) bucketed into 16 luminance bins -> mode = dominant background
                std::array<int, 16>   bin_count{};
                std::array<float, 16> bin_sum{};

                for (int gy = 0; gy < 5; ++gy) {
                    const int sy = 2 + gy * 4;
                    for (int gx = 0; gx < 5; ++gx) {
                        const int sx = 4 + gx * 8;
                        const uint32_t bgra = pixels[sy * kPatchW + sx];
                        const float b = static_cast<float>(bgra & 0xFFu);
                        const float g = static_cast<float>((bgra >> 8) & 0xFFu);
                        const float r = static_cast<float>((bgra >> 16) & 0xFFu);
                        const float luma = 0.299f * r + 0.587f * g + 0.114f * b;
                        const int bin = std::clamp(static_cast<int>(luma / 16.0f), 0, 15);
                        bin_count[static_cast<size_t>(bin)] += 1;
                        bin_sum[static_cast<size_t>(bin)]   += luma;
                    }
                }

                int best_bin = 0;
                for (int i = 1; i < 16; ++i) {
                    if (bin_count[static_cast<size_t>(i)] > bin_count[static_cast<size_t>(best_bin)]) {
                        best_bin = i;
                    }
                }
                const int best_cnt = bin_count[static_cast<size_t>(best_bin)];
                if (best_cnt > 0) {
                    const float dom_luma = bin_sum[static_cast<size_t>(best_bin)] / static_cast<float>(best_cnt);
                    DeleteObject(dib);
                    DeleteDC(mem_dc);
                    ReleaseDC(nullptr, screen_dc);

                    // Hysteresis prevents flickering on mid-gray surfaces
                    if (dom_luma < 115.0f) return true;
                    if (dom_luma > 145.0f) return false;

                    bool dwm_dark = prev_is_dark;
                    return query_dwm_dark(hwnd, dwm_dark) ? dwm_dark : prev_is_dark;
                }
            }
            DeleteObject(dib);
            DeleteDC(mem_dc);
        } else {
            if (dib) DeleteObject(dib);
            if (mem_dc) DeleteDC(mem_dc);
        }
        ReleaseDC(nullptr, screen_dc);
    }

    // Layer 3: Win11 DWM native dark-mode attribute -> Windows app theme fallback
    bool dwm_dark = prev_is_dark;
    if (query_dwm_dark(hwnd, dwm_dark)) {
        return dwm_dark;
    }
    return system_prefers_dark();
}

} // namespace liuguang::server
