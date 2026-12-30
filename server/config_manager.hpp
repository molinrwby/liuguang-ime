#pragma once

#include <string>
#include <vector>

namespace liuguang::server {

struct AppConfig {
    std::wstring name = L"流光蓝紫";
    std::wstring rime_dll_dir = L"third_party/librime/bin";
    std::wstring rime_user_dir = L"third_party/rime_ice";

    bool toggle_shift      = true;
    bool toggle_capslock   = true;
    bool toggle_ctrl_space = true;

    std::vector<std::wstring> default_english_apps;
    std::vector<std::wstring> default_chinese_apps;
    std::vector<std::wstring> extra_game_processes;

    bool game_guard_enabled         = true;
    bool auto_detect_fullscreen     = true;
    bool disable_shift_in_game      = true;
    bool pause_fx_in_game           = true;

    float left_border_px   = 1.5f;
    float bottom_border_px = 1.0f;
    float flow_speed       = 0.28f;
    std::wstring theme_mode = L"auto"; // "auto" | "dark" | "light"
    std::vector<std::wstring> dark_apps;
    std::vector<std::wstring> light_apps;

    bool  caret_fx_enabled = true;
    float lead_stiffness   = 56.0f;
    float trail_stiffness  = 14.5f;
    float skew             = 0.18f;
};

class ConfigManager {
public:
    bool Load(const std::wstring& path);
    const AppConfig& Get() const { return config_; }

private:
    void ApplyBuiltInDefaults();
    AppConfig config_{};
};

} // namespace liuguang::server
