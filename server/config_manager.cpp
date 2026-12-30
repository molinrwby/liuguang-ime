#include "server/config_manager.hpp"

#include <windows.h>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace liuguang::server {

namespace {

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return L"";
    const int needed = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    if (needed <= 1) return L"";
    std::wstring out(static_cast<size_t>(needed - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, out.data(), needed);
    return out;
}

// Tiny zero-dependency JSON reader covering strings, booleans, numbers, arrays, and nested objects.
class MiniJson {
public:
    enum class Type { Null, Bool, Number, String, Array, Object };
    Type type = Type::Null;
    bool bool_val = false;
    double num_val = 0.0;
    std::string str_val;
    std::vector<MiniJson> arr_val;
    std::unordered_map<std::string, MiniJson> obj_val;

    const MiniJson* Get(const std::string& key) const {
        if (type != Type::Object) return nullptr;
        auto it = obj_val.find(key);
        return (it != obj_val.end()) ? &it->second : nullptr;
    }

    static bool Parse(const std::string& text, MiniJson& out) {
        size_t pos = 0;
        SkipWs(text, pos);
        if (!ParseValue(text, pos, out)) return false;
        return true;
    }

private:
    static void SkipWs(const std::string& s, size_t& pos) {
        while (pos < s.size() && std::isspace(static_cast<unsigned char>(s[pos]))) ++pos;
    }

    static bool ParseString(const std::string& s, size_t& pos, std::string& out) {
        if (pos >= s.size() || s[pos] != '"') return false;
        ++pos;
        out.clear();
        while (pos < s.size()) {
            const char c = s[pos++];
            if (c == '"') return true;
            if (c == '\\' && pos < s.size()) {
                const char esc = s[pos++];
                switch (esc) {
                    case '"':  out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/':  out.push_back('/'); break;
                    case 'n':  out.push_back('\n'); break;
                    case 'r':  out.push_back('\r'); break;
                    case 't':  out.push_back('\t'); break;
                    default:   out.push_back(esc); break;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }

    static bool ParseValue(const std::string& s, size_t& pos, MiniJson& out) {
        SkipWs(s, pos);
        if (pos >= s.size()) return false;

        const char c = s[pos];
        if (c == '{') {
            out.type = Type::Object;
            ++pos;
            SkipWs(s, pos);
            if (pos < s.size() && s[pos] == '}') { ++pos; return true; }
            while (pos < s.size()) {
                std::string key;
                SkipWs(s, pos);
                if (!ParseString(s, pos, key)) return false;
                SkipWs(s, pos);
                if (pos >= s.size() || s[pos] != ':') return false;
                ++pos;
                MiniJson val;
                if (!ParseValue(s, pos, val)) return false;
                out.obj_val.emplace(std::move(key), std::move(val));
                SkipWs(s, pos);
                if (pos < s.size() && s[pos] == ',') { ++pos; continue; }
                if (pos < s.size() && s[pos] == '}') { ++pos; return true; }
                return false;
            }
            return false;
        }
        if (c == '[') {
            out.type = Type::Array;
            ++pos;
            SkipWs(s, pos);
            if (pos < s.size() && s[pos] == ']') { ++pos; return true; }
            while (pos < s.size()) {
                MiniJson val;
                if (!ParseValue(s, pos, val)) return false;
                out.arr_val.push_back(std::move(val));
                SkipWs(s, pos);
                if (pos < s.size() && s[pos] == ',') { ++pos; continue; }
                if (pos < s.size() && s[pos] == ']') { ++pos; return true; }
                return false;
            }
            return false;
        }
        if (c == '"') {
            out.type = Type::String;
            return ParseString(s, pos, out.str_val);
        }
        if (s.compare(pos, 4, "true") == 0) {
            out.type = Type::Bool; out.bool_val = true; pos += 4; return true;
        }
        if (s.compare(pos, 5, "false") == 0) {
            out.type = Type::Bool; out.bool_val = false; pos += 5; return true;
        }
        if (s.compare(pos, 4, "null") == 0) {
            out.type = Type::Null; pos += 4; return true;
        }
        if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
            char* end_ptr = nullptr;
            out.num_val = std::strtod(s.c_str() + pos, &end_ptr);
            if (end_ptr == s.c_str() + pos) return false;
            pos = static_cast<size_t>(end_ptr - s.c_str());
            out.type = Type::Number;
            return true;
        }
        return false;
    }
};

void AssignStringArray(const MiniJson* node, std::vector<std::wstring>& target) {
    if (!node || node->type != MiniJson::Type::Array) return;
    target.clear();
    for (const auto& item : node->arr_val) {
        if (item.type == MiniJson::Type::String) {
            target.push_back(Utf8ToWide(item.str_val));
        }
    }
}

void AssignBool(const MiniJson* node, bool& target) {
    if (node && node->type == MiniJson::Type::Bool) target = node->bool_val;
}

void AssignFloat(const MiniJson* node, float& target) {
    if (node && node->type == MiniJson::Type::Number) target = static_cast<float>(node->num_val);
}

void AssignWideString(const MiniJson* node, std::wstring& target) {
    if (node && node->type == MiniJson::Type::String) target = Utf8ToWide(node->str_val);
}

} // namespace

void ConfigManager::ApplyBuiltInDefaults() {
    config_ = AppConfig{};
    config_.rime_dll_dir  = L"third_party/librime/dist/lib";
    config_.rime_user_dir = L"third_party/rime_ice";
    config_.default_english_apps = {
        L"Code.exe",
        L"WindowsTerminal.exe",
        L"powershell.exe",
        L"pwsh.exe",
        L"cmd.exe",
        L"devenv.exe",
        L"idea64.exe",
        L"pycharm64.exe",
        L"clion64.exe",
        L"rider64.exe",
        L"cursor.exe"
    };
    config_.default_chinese_apps = {
        L"WeChat.exe",
        L"Weixin.exe",
        L"QQ.exe",
        L"DingTalk.exe",
        L"Feishu.exe",
        L"WINWORD.EXE",
        L"wps.exe",
        L"Notion.exe"
    };
    config_.extra_game_processes = {
        L"ffxiv_dx11.exe",
        L"YuanShen.exe",
        L"StarRail.exe",
        L"cs2.exe",
        L"VALORANT-Win64-Shipping.exe"
    };
}

bool ConfigManager::Load(const std::wstring& path) {
    ApplyBuiltInDefaults();

    std::ifstream ifs(path);
    if (!ifs.is_open()) {
        return false;
    }

    std::stringstream buffer;
    buffer << ifs.rdbuf();
    MiniJson root;
    if (!MiniJson::Parse(buffer.str(), root) || root.type != MiniJson::Type::Object) {
        return false;
    }

    AssignWideString(root.Get("name"), config_.name);

    if (const auto* eng = root.Get("engine")) {
        AssignWideString(eng->Get("rime_dll_dir"), config_.rime_dll_dir);
        AssignWideString(eng->Get("rime_user_dir"), config_.rime_user_dir);
    }

    if (const auto* rules = root.Get("app_rules")) {
        AssignStringArray(rules->Get("default_english"), config_.default_english_apps);
        AssignStringArray(rules->Get("default_chinese"), config_.default_chinese_apps);
    }

    if (const auto* gg = root.Get("game_guard")) {
        AssignBool(gg->Get("enabled"), config_.game_guard_enabled);
        AssignBool(gg->Get("auto_detect_fullscreen"), config_.auto_detect_fullscreen);
        AssignBool(gg->Get("disable_shift_toggle_in_game"), config_.disable_shift_in_game);
        AssignBool(gg->Get("pause_fx_in_game"), config_.pause_fx_in_game);
        AssignStringArray(gg->Get("extra_game_processes"), config_.extra_game_processes);
    }

    if (const auto* ui = root.Get("ui")) {
        AssignFloat(ui->Get("left_border_px"), config_.left_border_px);
        AssignFloat(ui->Get("bottom_border_px"), config_.bottom_border_px);
        AssignFloat(ui->Get("flow_speed"), config_.flow_speed);
        AssignWideString(ui->Get("theme_mode"), config_.theme_mode);
        AssignStringArray(ui->Get("dark_apps"), config_.dark_apps);
        AssignStringArray(ui->Get("light_apps"), config_.light_apps);
    }

    if (const auto* fx = root.Get("caret_fx")) {
        AssignBool(fx->Get("enabled"), config_.caret_fx_enabled);
        AssignFloat(fx->Get("lead_stiffness"), config_.lead_stiffness);
        AssignFloat(fx->Get("trail_stiffness"), config_.trail_stiffness);
        AssignFloat(fx->Get("skew"), config_.skew);
    }

    return true;
}

} // namespace liuguang::server
