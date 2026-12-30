#pragma once

#include "server/config_manager.hpp"
#include <string>

namespace liuguang::server {

enum class AppModePolicy {
    KeepCurrent,
    PreferEnglish,
    PreferChinese,
    ForceGamePassthrough
};

struct ForegroundStatus {
    std::wstring  process_name;
    bool          is_fullscreen = false;
    bool          is_game_guard = false;
    AppModePolicy policy        = AppModePolicy::KeepCurrent;
};

class AppWatcher {
public:
    ForegroundStatus Poll(const AppConfig& cfg) const;
    // 3-layer theme detection: app override list -> BitBlt 25-pt dominant luminance (with hysteresis) -> DWM / OS fallback.
    static bool DetectWindowIsDark(
        void* hwnd_ptr,
        const AppConfig& cfg,
        const std::wstring& process_name,
        bool prev_is_dark,
        int hint_x = -1,
        int hint_y = -1
    );

private:
    static std::wstring GetProcessBaseName(unsigned long pid);
    static bool IsWindowFullscreen(void* hwnd_ptr);
    static bool ContainsCaseInsensitive(const std::vector<std::wstring>& list, const std::wstring& target);
};

} // namespace liuguang::server
