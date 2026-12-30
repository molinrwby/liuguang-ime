#include "engine/rime_engine.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <unordered_set>

namespace fs = std::filesystem;

namespace liuguang::engine {

namespace {

std::wstring AsciiToWide(const std::string& s) {
    return std::wstring(s.begin(), s.end());
}

std::wstring Utf8ToWide(const char* utf8) {
    if (!utf8 || !*utf8) return L"";
    const int needed = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, nullptr, 0);
    if (needed <= 1) return L"";
    std::wstring out(static_cast<size_t>(needed - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8, -1, out.data(), needed);
    return out;
}

std::string WideToUtf8(const std::wstring& wide) {
    if (wide.empty()) return "";
    const int needed = WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (needed <= 1) return "";
    std::string out(static_cast<size_t>(needed - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), -1, out.data(), needed, nullptr, nullptr);
    return out;
}

std::string ToLowerAscii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    return s;
}

fs::path GetExecutableDir() {
    wchar_t buf[MAX_PATH * 2]{};
    DWORD len = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
    if (len == 0) return fs::current_path();
    return fs::path(std::wstring(buf, len)).parent_path();
}

std::string MakeContextKey(wchar_t prev_char, const std::string& input_key) {
    std::wstring prev_w(1, prev_char);
    return WideToUtf8(prev_w) + "|" + ToLowerAscii(input_key);
}

bool EndsWithAny(const std::wstring& tail, const std::initializer_list<const wchar_t*>& suffixes) {
    for (const wchar_t* suf : suffixes) {
        const size_t len = wcslen(suf);
        if (tail.size() >= len && tail.compare(tail.size() - len, len, suf) == 0) {
            return true;
        }
    }
    return false;
}

bool CharInSet(wchar_t ch, const wchar_t* set) {
    return set && wcschr(set, ch) != nullptr;
}

bool IsSentenceDelimiter(wchar_t ch) {
    static constexpr const wchar_t* kDelims = L"。！？；，,.!?;:\r\n";
    return CharInSet(ch, kDelims);
}

// Built-in Chinese grammatical context disambiguation for high-frequency homophones (吧/把, 的/得/地, 在/再, 那/哪).
std::wstring GetBuiltinContextPreference(const std::wstring& tail, const std::string& raw_input) {
    const std::string key = ToLowerAscii(raw_input);
    const wchar_t last_ch = tail.empty() ? L'\0' : tail.back();

    if (key == "ba") {
        if (EndsWithAny(tail, {L"可以", L"加上", L"算了", L"好的", L"行了", L"走吧", L"来吧", L"试试", L"看看", L"歇歇", L"等等", L"改改", L"换换", L"好吗", L"这样", L"那就", L"那好", L"开始", L"继续"})) {
            return L"吧";
        }
        if (EndsWithAny(tail, {L"帮我", L"给我", L"让我", L"不要", L"记得", L"赶紧", L"快去", L"先去", L"请你", L"麻烦"})) {
            return L"把";
        }
        if (tail.empty() || CharInSet(last_ch, L"我你他她它请别先再就想能要会帮给让叫快")) {
            return L"把";
        }
        if (CharInSet(last_ch, L"好行走来去上了的呢啊算对看试吃玩睡停等问说讲写发改加换关开删留用买卖学做干搞弄找以没不真太挺蛮少多大小长短高低新旧错假晚早累饿困忙烦难贵远近冷热")) {
            return L"吧";
        }
    } else if (key == "de") {
        if (EndsWithAny(tail, {L"慢慢", L"轻轻", L"静静", L"默默", L"悄悄", L"渐渐", L"仔细", L"认真", L"努力", L"小心", L"开心", L"耐心", L"放心", L"狠狠"})) {
            return L"地";
        }
        if (!tail.empty() && CharInSet(last_ch, L"觉值记晓懂懒舍恨使变写跑走说看听做长过吃玩睡哭笑飞开打")) {
            return L"得";
        }
        return L"的";
    } else if (key == "zai") {
        if (!tail.empty() && CharInSet(last_ch, L"不别一又没未能想要请先稍等明下改后")) {
            return L"再";
        }
        return L"在";
    } else if (key == "na") {
        if (!tail.empty() && CharInSet(last_ch, L"在去到从往来是有住")) {
            return L"哪";
        }
        return L"那";
    }

    return L"";
}

// Convert Windows Virtual-Key + modifiers into X11 keysym expected by librime.
int MapVkToKeysym(const ipc::KeyEventPayload& key, int& out_mask) {
    out_mask = 0;
    const bool shift = (key.modifiers & 1u) != 0;
    const bool ctrl  = (key.modifiers & 2u) != 0;
    const bool alt   = (key.modifiers & 4u) != 0;

    if (shift) out_mask |= 1;  // kShiftMask
    if (ctrl)  out_mask |= 4;  // kControlMask
    if (alt)   out_mask |= 8;  // kAltMask

    const uint32_t vk = key.vk_code;
    if (vk >= 'A' && vk <= 'Z') {
        return shift ? static_cast<int>(vk) : static_cast<int>(vk - 'A' + 'a');
    }
    if (vk >= '0' && vk <= '9') {
        if (!shift) return static_cast<int>(vk);
        static constexpr char kShiftedDigits[10] = {')', '!', '@', '#', '$', '%', '^', '&', '*', '('};
        return static_cast<int>(kShiftedDigits[vk - '0']);
    }

    switch (vk) {
        case VK_BACK:       return 0xff08;
        case VK_TAB:        return 0xff09;
        case VK_RETURN:     return 0xff0d;
        case VK_ESCAPE:     return 0xff1b;
        case VK_SPACE:      return 0x0020;
        case VK_PRIOR:      return 0xff55; // Page_Up
        case VK_NEXT:       return 0xff56; // Page_Down
        case VK_END:        return 0xff57;
        case VK_HOME:       return 0xff50;
        case VK_LEFT:       return 0xff51;
        case VK_UP:         return 0xff52;
        case VK_RIGHT:      return 0xff53;
        case VK_DOWN:       return 0xff54;
        case VK_DELETE:     return 0xffff;
        case VK_OEM_MINUS:  return shift ? '_' : '-';
        case VK_OEM_PLUS:   return shift ? '+' : '=';
        case VK_OEM_1:      return shift ? ':' : ';';
        case VK_OEM_2:      return shift ? '?' : '/';
        case VK_OEM_3:      return shift ? '~' : '`';
        case VK_OEM_4:      return shift ? '{' : '[';
        case VK_OEM_5:      return shift ? '|' : '\\';
        case VK_OEM_6:      return shift ? '}' : ']';
        case VK_OEM_7:      return shift ? '"' : '\'';
        case VK_OEM_COMMA:  return shift ? '<' : ',';
        case VK_OEM_PERIOD: return shift ? '>' : '.';
        default:            return 0;
    }
}

void LoadFreqFile(
    const std::wstring& path,
    std::unordered_map<std::string, std::unordered_map<std::wstring, std::pair<uint32_t, uint64_t>>>& out,
    uint64_t& max_tick) {
    out.clear();
    if (path.empty()) return;

    std::ifstream ifs(fs::path(path), std::ios::binary);
    if (!ifs.is_open()) return;

    std::string line;
    while (std::getline(ifs, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;

        const size_t t1 = line.find('\t');
        if (t1 == std::string::npos) continue;
        const size_t t2 = line.find('\t', t1 + 1);
        if (t2 == std::string::npos) continue;
        const size_t t3 = line.find('\t', t2 + 1);
        if (t3 == std::string::npos) continue;

        std::string key = line.substr(0, t1);
        std::wstring word = Utf8ToWide(line.substr(t1 + 1, t2 - t1 - 1).c_str());
        if (key.empty() || word.empty()) continue;

        uint32_t count = 0;
        uint64_t tick  = 0;
        try {
            count = static_cast<uint32_t>(std::stoul(line.substr(t2 + 1, t3 - t2 - 1)));
            tick  = static_cast<uint64_t>(std::stoull(line.substr(t3 + 1)));
        } catch (...) {
            continue;
        }
        if (count == 0) continue;

        out[key][word] = {count, tick};
        if (tick > max_tick) max_tick = tick;
    }
}

} // namespace

RimeEngine::~RimeEngine() {
    Shutdown();
}

void RimeEngine::LoadUserFreq() {
    std::unordered_map<std::string, std::unordered_map<std::wstring, std::pair<uint32_t, uint64_t>>> tmp;
    LoadFreqFile(freq_file_path_, tmp, use_tick_);
    user_freq_.clear();
    for (auto& [k, m] : tmp) {
        const std::string low_k = ToLowerAscii(k);
        for (auto& [w, p] : m) {
            user_freq_[low_k][w] = FreqEntry{p.first, p.second};
        }
    }
}

void RimeEngine::LoadContextFreq() {
    std::unordered_map<std::string, std::unordered_map<std::wstring, std::pair<uint32_t, uint64_t>>> tmp;
    LoadFreqFile(ctx_file_path_, tmp, use_tick_);
    context_freq_.clear();
    for (auto& [k, m] : tmp) {
        for (auto& [w, p] : m) {
            context_freq_[k][w] = FreqEntry{p.first, p.second};
        }
    }
}

void RimeEngine::SaveUserFreq() const {
    if (freq_file_path_.empty()) return;

    fs::path p(freq_file_path_);
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);

    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) return;

    for (const auto& [key, words] : user_freq_) {
        if (key.find('\t') != std::string::npos || key.find('\n') != std::string::npos) continue;
        for (const auto& [word, entry] : words) {
            if (entry.count == 0) continue;
            const std::string word_utf8 = WideToUtf8(word);
            if (word_utf8.empty() || word_utf8.find('\t') != std::string::npos || word_utf8.find('\n') != std::string::npos) {
                continue;
            }
            ofs << key << '\t' << word_utf8 << '\t' << entry.count << '\t' << entry.last_tick << '\n';
        }
    }
}

void RimeEngine::SaveContextFreq() const {
    if (ctx_file_path_.empty()) return;

    fs::path p(ctx_file_path_);
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);

    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) return;

    for (const auto& [key, words] : context_freq_) {
        if (key.find('\t') != std::string::npos || key.find('\n') != std::string::npos) continue;
        for (const auto& [word, entry] : words) {
            if (entry.count == 0) continue;
            const std::string word_utf8 = WideToUtf8(word);
            if (word_utf8.empty() || word_utf8.find('\t') != std::string::npos || word_utf8.find('\n') != std::string::npos) {
                continue;
            }
            ofs << key << '\t' << word_utf8 << '\t' << entry.count << '\t' << entry.last_tick << '\n';
        }
    }
}

void RimeEngine::RecordUserChoice(const std::string& input_key, const std::wstring& word) {
    if (input_key.empty() || word.empty()) return;
    const std::string key = ToLowerAscii(input_key);
    auto& entry = user_freq_[key][word];
    entry.count     += 1;
    entry.last_tick  = ++use_tick_;
    SaveUserFreq();
}

void RimeEngine::RecordContextChoice(wchar_t prev_char, const std::string& input_key, const std::wstring& word) {
    if (prev_char == L'\0' || input_key.empty() || word.empty()) return;
    const std::string ctx_key = MakeContextKey(prev_char, input_key);
    auto& entry = context_freq_[ctx_key][word];
    entry.count     += 1;
    entry.last_tick  = ++use_tick_;
    SaveContextFreq();
}

void RimeEngine::RemoveUserChoice(const std::string& input_key, const std::wstring& word) {
    if (input_key.empty() || word.empty()) return;
    const std::string key = ToLowerAscii(input_key);
    auto it = user_freq_.find(key);
    if (it != user_freq_.end() && it->second.erase(word) > 0) {
        if (it->second.empty()) user_freq_.erase(it);
        SaveUserFreq();
    }
    if (!last_committed_tail_.empty()) {
        const std::string ctx_key = MakeContextKey(last_committed_tail_.back(), key);
        auto cit = context_freq_.find(ctx_key);
        if (cit != context_freq_.end() && cit->second.erase(word) > 0) {
            if (cit->second.empty()) context_freq_.erase(cit);
            SaveContextFreq();
        }
    }
}

void RimeEngine::UpdateContextTail(const std::wstring& committed) {
    if (committed.empty()) return;
    for (wchar_t ch : committed) {
        if (IsSentenceDelimiter(ch)) {
            last_committed_tail_.clear();
        } else {
            last_committed_tail_.push_back(ch);
            if (last_committed_tail_.size() > 2) {
                last_committed_tail_.erase(0, last_committed_tail_.size() - 2);
            }
        }
    }
}

void RimeEngine::ClearContext() {
    last_committed_tail_.clear();
}

std::string RimeEngine::GetCurrentRawInput() const {
#ifdef LIUGUANG_HAS_RIME_HEADER
    if (rime_ready_ && rime_api_ && rime_api_->get_input) {
        const char* raw = rime_api_->get_input(session_id_);
        if (raw && *raw) {
            return ToLowerAscii(std::string(raw));
        }
    }
#endif
    return ToLowerAscii(raw_pinyin_);
}

bool RimeEngine::Initialize(const std::wstring& dll_dir, const std::wstring& user_dir) {
    if (initialized_) return true;

    const fs::path exe_dir = GetExecutableDir();
    const fs::path udata_dir = exe_dir / L"rime_user_data";
    std::error_code ec;
    fs::create_directories(udata_dir, ec);
    freq_file_path_ = (udata_dir / L"liuguang_freq.tsv").wstring();
    ctx_file_path_  = (udata_dir / L"liuguang_ctx.tsv").wstring();

    use_tick_ = 0;
    LoadUserFreq();
    LoadContextFreq();
    LoadFallbackDictionary();

#ifdef LIUGUANG_HAS_RIME_HEADER
    if (InitNativeRime(dll_dir, user_dir)) {
        initialized_ = true;
        return true;
    }
#else
    (void)dll_dir;
    (void)user_dir;
#endif

    schema_name_ = L"内置词库";
    initialized_ = true;
    return true;
}

bool RimeEngine::InitNativeRime(const std::wstring& dll_dir, const std::wstring& shared_dir_hint) {
#ifdef LIUGUANG_HAS_RIME_HEADER
    const fs::path exe_dir = GetExecutableDir();

    std::vector<fs::path> dll_candidates = {
        exe_dir / L"rime.dll",
        fs::path(dll_dir) / L"rime.dll",
        exe_dir / L".." / L".." / L"third_party" / L"librime" / L"dist" / L"lib" / L"rime.dll",
        exe_dir / L".." / L".." / L"third_party" / L"librime" / L"bin" / L"rime.dll"
    };

    for (const auto& candidate : dll_candidates) {
        std::error_code ec;
        if (!candidate.empty() && fs::exists(candidate, ec)) {
            rime_module_ = LoadLibraryW(candidate.wstring().c_str());
            if (rime_module_) break;
        }
    }
    if (!rime_module_) return false;

    using RimeGetApiFn = RimeApi* (*)();
    auto get_api = reinterpret_cast<RimeGetApiFn>(GetProcAddress(rime_module_, "rime_get_api"));
    if (!get_api) {
        FreeLibrary(rime_module_);
        rime_module_ = nullptr;
        return false;
    }

    rime_api_ = get_api();
    if (!rime_api_ || !rime_api_->setup || !rime_api_->initialize || !rime_api_->create_session) {
        FreeLibrary(rime_module_);
        rime_module_ = nullptr;
        rime_api_ = nullptr;
        return false;
    }

    std::vector<fs::path> shared_candidates = {
        exe_dir / L"rime_ice",
        fs::path(shared_dir_hint),
        exe_dir / L".." / L".." / L"third_party" / L"rime_ice"
    };
    fs::path shared_dir;
    for (const auto& candidate : shared_candidates) {
        std::error_code ec;
        if (!candidate.empty() && fs::exists(candidate / L"rime_ice.schema.yaml", ec)) {
            shared_dir = fs::canonical(candidate, ec);
            if (!ec) break;
        }
    }
    if (shared_dir.empty()) {
        FreeLibrary(rime_module_);
        rime_module_ = nullptr;
        rime_api_ = nullptr;
        return false;
    }

    const fs::path user_dir = exe_dir / L"rime_user_data";
    const fs::path log_dir  = user_dir / L"logs";
    std::error_code ec;
    fs::create_directories(user_dir, ec);
    fs::create_directories(log_dir, ec);

    const std::string shared_utf8 = WideToUtf8(shared_dir.wstring());
    const std::string user_utf8   = WideToUtf8(user_dir.wstring());
    const std::string log_utf8    = WideToUtf8(log_dir.wstring());

    RIME_STRUCT(RimeTraits, traits);
    traits.shared_data_dir        = shared_utf8.c_str();
    traits.user_data_dir          = user_utf8.c_str();
    traits.distribution_name      = "流光蓝紫";
    traits.distribution_code_name = "liuguang_ime";
    traits.distribution_version   = "0.1.0";
    traits.app_name               = "rime.liuguang";
    traits.min_log_level          = 2;
    traits.log_dir                = log_utf8.c_str();

    rime_api_->setup(&traits);
    rime_api_->initialize(&traits);

    if (rime_api_->start_maintenance && rime_api_->join_maintenance_thread) {
        if (rime_api_->start_maintenance(False)) {
            rime_api_->join_maintenance_thread();
        }
    }

    session_id_ = rime_api_->create_session();
    if (!session_id_) {
        rime_api_->finalize();
        FreeLibrary(rime_module_);
        rime_module_ = nullptr;
        rime_api_ = nullptr;
        return false;
    }

    if (rime_api_->select_schema) {
        rime_api_->select_schema(session_id_, "rime_ice");
    }
    if (rime_api_->set_option) {
        rime_api_->set_option(session_id_, "ascii_mode", !is_chinese_);
    }

    rime_ready_  = true;
    schema_name_ = L"雾凇拼音 (librime)";
    return true;
#else
    (void)dll_dir;
    (void)shared_dir_hint;
    return false;
#endif
}

void RimeEngine::LoadFallbackDictionary() {
    fallback_dict_ = {
        {"liuguang",   {L"流光", L"留光", L"流", L"光"}},
        {"lanzhi",     {L"蓝紫", L"揽指", L"蓝", L"紫"}},
        {"shurufa",    {L"输入法", L"输入", L"舒服", L"书房"}},
        {"jijian",     {L"极简", L"基建", L"机件", L"急件"}},
        {"guangdai",   {L"光带", L"广带", L"光", L"带"}},
        {"laowu",      {L"老吴", L"劳务", L"老五", L"老"}},
        {"vscode",     {L"vscode", L"VSCode", L"VS Code", L"code"}},
        {"nihao",      {L"你好", L"拟好", L"你", L"好"}},
        {"zhongwen",   {L"中文", L"重温", L"终", L"文"}},
        {"ba",         {L"把", L"吧", L"八", L"巴"}}
    };
}

void RimeEngine::RefreshFallbackCandidates() {
    candidates_.clear();
    cand_rime_indices_.clear();
    active_index_ = 0;
    page_index_   = 0;
    is_last_page_ = true;
    preedit_display_ = AsciiToWide(raw_pinyin_);

    if (raw_pinyin_.empty()) return;

    std::vector<std::wstring> base;
    auto it = fallback_dict_.find(raw_pinyin_);
    if (it != fallback_dict_.end()) {
        base = it->second;
    } else {
        for (const auto& [key, words] : fallback_dict_) {
            if (key.rfind(raw_pinyin_, 0) == 0) {
                base = words;
                break;
            }
        }
    }
    if (base.empty()) {
        base.push_back(AsciiToWide(raw_pinyin_));
    }

    const std::string low_key = ToLowerAscii(raw_pinyin_);
    const std::wstring builtin_pref = GetBuiltinContextPreference(last_committed_tail_, low_key);
    const wchar_t prev_ch = last_committed_tail_.empty() ? L'\0' : last_committed_tail_.back();
    const auto ctx_it = (prev_ch != L'\0') ? context_freq_.find(MakeContextKey(prev_ch, low_key)) : context_freq_.end();
    const auto uni_it = user_freq_.find(low_key);

    auto rank = [&](const std::wstring& w) -> std::tuple<int, uint32_t, uint64_t> {
        if (ctx_it != context_freq_.end()) {
            const auto h = ctx_it->second.find(w);
            if (h != ctx_it->second.end()) return {3, h->second.count, h->second.last_tick};
        }
        if (!builtin_pref.empty() && w == builtin_pref) {
            return {2, 1, 0};
        }
        if (uni_it != user_freq_.end()) {
            const auto h = uni_it->second.find(w);
            if (h != uni_it->second.end()) return {1, h->second.count, h->second.last_tick};
        }
        return {0, 0, 0};
    };

    std::stable_sort(base.begin(), base.end(), [&](const std::wstring& a, const std::wstring& b) {
        return rank(a) > rank(b);
    });

    for (size_t i = 0; i < base.size(); ++i) {
        candidates_.push_back({base[i], L""});
        cand_rime_indices_.push_back(static_cast<int32_t>(i));
    }
}

KeyProcessResult RimeEngine::ProcessKey(const ipc::KeyEventPayload& key) {
    if (!initialized_ || !key.is_key_down) {
        return KeyProcessResult::NotHandled;
    }

    committed_text_.clear();
    if (!is_chinese_) {
        return KeyProcessResult::NotHandled;
    }

#ifdef LIUGUANG_HAS_RIME_HEADER
    if (rime_ready_) {
        return ProcessKeyNative(key);
    }
#endif
    return ProcessKeyFallback(key);
}

KeyProcessResult RimeEngine::ProcessKeyNative(const ipc::KeyEventPayload& key) {
#ifdef LIUGUANG_HAS_RIME_HEADER
    const bool shift = (key.modifiers & 1u) != 0;
    const bool ctrl  = (key.modifiers & 2u) != 0;
    const bool alt   = (key.modifiers & 4u) != 0;

    if (!candidates_.empty() && !alt) {
        if (ctrl && key.vk_code == VK_DELETE) {
            const std::string raw_key = GetCurrentRawInput();
            if (active_index_ >= 0 && active_index_ < static_cast<int32_t>(candidates_.size())) {
                RemoveUserChoice(raw_key, candidates_[active_index_].text);
                if (rime_api_->delete_candidate && active_index_ < static_cast<int32_t>(cand_rime_indices_.size())) {
                    rime_api_->delete_candidate(session_id_, static_cast<size_t>(cand_rime_indices_[active_index_]));
                }
            }
            RefreshNativeState();
            return KeyProcessResult::Handled;
        }

        if (!ctrl && !shift && (key.vk_code == VK_RIGHT || key.vk_code == VK_TAB)) {
            active_index_ = (active_index_ + 1) % static_cast<int32_t>(candidates_.size());
            return KeyProcessResult::Handled;
        }
        if (!ctrl && !shift && key.vk_code == VK_LEFT) {
            const int32_t count = static_cast<int32_t>(candidates_.size());
            active_index_ = (active_index_ - 1 + count) % count;
            return KeyProcessResult::Handled;
        }

        int32_t sel_idx = -1;
        if (!ctrl && !shift && key.vk_code == VK_SPACE) {
            sel_idx = active_index_;
        } else if (!ctrl && !shift && key.vk_code >= '1' && key.vk_code <= '9') {
            const int32_t digit_idx = static_cast<int32_t>(key.vk_code - '1');
            if (digit_idx >= 0 && digit_idx < static_cast<int32_t>(candidates_.size())) {
                sel_idx = digit_idx;
            }
        }

        if (sel_idx >= 0 && sel_idx < static_cast<int32_t>(candidates_.size()) &&
            sel_idx < static_cast<int32_t>(cand_rime_indices_.size()) &&
            rime_api_->select_candidate) {
            const std::string raw_key  = GetCurrentRawInput();
            const std::wstring chosen  = candidates_[sel_idx].text;
            const int32_t global_index = cand_rime_indices_[sel_idx];
            const wchar_t prev_ch      = last_committed_tail_.empty() ? L'\0' : last_committed_tail_.back();

            rime_api_->select_candidate(session_id_, static_cast<size_t>(global_index));
            RecordUserChoice(raw_key, chosen);
            if (prev_ch != L'\0') {
                RecordContextChoice(prev_ch, raw_key, chosen);
            }

            bool has_commit = false;
            RIME_STRUCT(RimeCommit, commit);
            if (rime_api_->get_commit(session_id_, &commit)) {
                if (commit.text && *commit.text) {
                    committed_text_ = Utf8ToWide(commit.text);
                    has_commit = !committed_text_.empty();
                }
                rime_api_->free_commit(&commit);
            }
            if (has_commit) {
                UpdateContextTail(committed_text_);
            } else {
                UpdateContextTail(chosen);
            }
            RefreshNativeState();
            return has_commit ? KeyProcessResult::Committed : KeyProcessResult::Handled;
        }
    }

    int mask = 0;
    const int keysym = MapVkToKeysym(key, mask);
    if (keysym == 0) {
        return KeyProcessResult::NotHandled;
    }

    const Bool handled = rime_api_->process_key(session_id_, keysym, mask);
    bool has_commit = false;

    RIME_STRUCT(RimeCommit, commit);
    if (rime_api_->get_commit(session_id_, &commit)) {
        if (commit.text && *commit.text) {
            committed_text_ = Utf8ToWide(commit.text);
            has_commit = !committed_text_.empty();
        }
        rime_api_->free_commit(&commit);
    }
    if (has_commit) {
        UpdateContextTail(committed_text_);
    }

    RefreshNativeState();

    if (has_commit) {
        return KeyProcessResult::Committed;
    }
    return handled ? KeyProcessResult::Handled : KeyProcessResult::NotHandled;
#else
    (void)key;
    return KeyProcessResult::NotHandled;
#endif
}

void RimeEngine::RefreshNativeState() {
#ifdef LIUGUANG_HAS_RIME_HEADER
    if (!rime_ready_) return;

    candidates_.clear();
    cand_rime_indices_.clear();
    preedit_display_.clear();
    raw_pinyin_.clear();
    active_index_ = 0;
    page_index_   = 0;
    is_last_page_ = true;

    RIME_STRUCT(RimeContext, ctx);
    if (!rime_api_->get_context(session_id_, &ctx)) {
        return;
    }

    if (ctx.composition.preedit && *ctx.composition.preedit) {
        preedit_display_ = Utf8ToWide(ctx.composition.preedit);
        raw_pinyin_      = ctx.composition.preedit;
    }
    const int page_size = (ctx.menu.page_size > 0) ? ctx.menu.page_size : 5;
    page_index_   = ctx.menu.page_no;
    is_last_page_ = (ctx.menu.is_last_page != False);

    const std::string raw_key       = GetCurrentRawInput();
    const wchar_t     prev_ch       = last_committed_tail_.empty() ? L'\0' : last_committed_tail_.back();
    const std::wstring builtin_pref = GetBuiltinContextPreference(last_committed_tail_, raw_key);
    const auto ctx_it  = (prev_ch != L'\0') ? context_freq_.find(MakeContextKey(prev_ch, raw_key)) : context_freq_.end();
    const auto freq_it = user_freq_.find(raw_key);

    const bool has_ctx_freq  = (ctx_it != context_freq_.end() && !ctx_it->second.empty());
    const bool has_uni_freq  = (freq_it != user_freq_.end() && !freq_it->second.empty());
    const bool has_builtin   = !builtin_pref.empty();
    const bool promote_page0 = (page_index_ == 0 && (has_ctx_freq || has_uni_freq || has_builtin) &&
                                rime_api_->candidate_list_begin &&
                                rime_api_->candidate_list_next && rime_api_->candidate_list_end);

    if (promote_page0) {
        struct RankedItem {
            ipc::CandidateItem item;
            int32_t            global_index = 0;
            int                tier         = 0; // 3=personal context, 2=grammar context, 1=personal unigram
            uint32_t           count        = 0;
            uint64_t           last_tick    = 0;
        };
        std::vector<RankedItem> promoted;
        std::vector<std::pair<ipc::CandidateItem, int32_t>> page0_native;
        std::unordered_set<std::wstring> seen_promoted;

        RimeCandidateListIterator iter{};
        if (rime_api_->candidate_list_begin(session_id_, &iter)) {
            int scanned = 0;
            while (rime_api_->candidate_list_next(&iter) && scanned < 50) {
                ipc::CandidateItem ci;
                ci.text    = Utf8ToWide(iter.candidate.text);
                ci.comment = Utf8ToWide(iter.candidate.comment);

                if (scanned < page_size) {
                    page0_native.emplace_back(ci, iter.index);
                }

                int tier = 0;
                uint32_t cnt = 0;
                uint64_t tick = 0;
                if (has_ctx_freq) {
                    const auto h = ctx_it->second.find(ci.text);
                    if (h != ctx_it->second.end()) {
                        tier = 3; cnt = h->second.count; tick = h->second.last_tick;
                    }
                }
                if (tier == 0 && has_builtin && ci.text == builtin_pref) {
                    tier = 2; cnt = 1; tick = 0;
                }
                if (tier == 0 && has_uni_freq) {
                    const auto h = freq_it->second.find(ci.text);
                    if (h != freq_it->second.end()) {
                        tier = 1; cnt = h->second.count; tick = h->second.last_tick;
                    }
                }

                if (tier > 0 && seen_promoted.insert(ci.text).second) {
                    promoted.push_back({std::move(ci), iter.index, tier, cnt, tick});
                }
                ++scanned;
            }
            rime_api_->candidate_list_end(&iter);
        }

        std::sort(promoted.begin(), promoted.end(), [](const RankedItem& a, const RankedItem& b) {
            if (a.tier != b.tier)   return a.tier > b.tier;
            if (a.count != b.count) return a.count > b.count;
            return a.last_tick > b.last_tick;
        });

        std::unordered_set<std::wstring> added;
        for (auto& p : promoted) {
            if (static_cast<int>(candidates_.size()) >= page_size) break;
            if (added.insert(p.item.text).second) {
                candidates_.push_back(std::move(p.item));
                cand_rime_indices_.push_back(p.global_index);
            }
        }
        for (auto& [ci, gidx] : page0_native) {
            if (static_cast<int>(candidates_.size()) >= page_size) break;
            if (added.insert(ci.text).second) {
                candidates_.push_back(std::move(ci));
                cand_rime_indices_.push_back(gidx);
            }
        }
        active_index_ = 0;
    } else {
        active_index_ = ctx.menu.highlighted_candidate_index;
        for (int i = 0; i < ctx.menu.num_candidates; ++i) {
            ipc::CandidateItem item;
            item.text    = Utf8ToWide(ctx.menu.candidates[i].text);
            item.comment = Utf8ToWide(ctx.menu.candidates[i].comment);
            candidates_.push_back(std::move(item));
            cand_rime_indices_.push_back(page_index_ * page_size + i);
        }
    }

    if (active_index_ < 0 || active_index_ >= static_cast<int32_t>(candidates_.size())) {
        active_index_ = 0;
    }
    rime_api_->free_context(&ctx);
#endif
}

KeyProcessResult RimeEngine::ProcessKeyFallback(const ipc::KeyEventPayload& key) {
    const bool ctrl = (key.modifiers & 2u) != 0;

    if (key.vk_code >= 'A' && key.vk_code <= 'Z') {
        const char ch = static_cast<char>(std::tolower(static_cast<unsigned char>(key.vk_code)));
        if (raw_pinyin_.size() < 32) {
            raw_pinyin_.push_back(ch);
            RefreshFallbackCandidates();
        }
        return KeyProcessResult::Handled;
    }

    if (raw_pinyin_.empty()) {
        return KeyProcessResult::NotHandled;
    }

    if (ctrl && key.vk_code == VK_DELETE && active_index_ >= 0 && active_index_ < static_cast<int32_t>(candidates_.size())) {
        RemoveUserChoice(raw_pinyin_, candidates_[active_index_].text);
        RefreshFallbackCandidates();
        return KeyProcessResult::Handled;
    }

    if (key.vk_code == VK_BACK) {
        raw_pinyin_.pop_back();
        RefreshFallbackCandidates();
        return KeyProcessResult::Handled;
    }

    if (key.vk_code == VK_ESCAPE) {
        Reset();
        return KeyProcessResult::Handled;
    }

    if (key.vk_code == VK_RIGHT || key.vk_code == VK_TAB) {
        if (!candidates_.empty()) {
            active_index_ = (active_index_ + 1) % static_cast<int32_t>(candidates_.size());
        }
        return KeyProcessResult::Handled;
    }

    if (key.vk_code == VK_LEFT) {
        if (!candidates_.empty()) {
            const int32_t count = static_cast<int32_t>(candidates_.size());
            active_index_ = (active_index_ - 1 + count) % count;
        }
        return KeyProcessResult::Handled;
    }

    if (key.vk_code == VK_SPACE || key.vk_code == VK_RETURN) {
        if (key.vk_code == VK_SPACE && !candidates_.empty()) {
            committed_text_ = candidates_[active_index_].text;
            RecordUserChoice(raw_pinyin_, committed_text_);
            if (!last_committed_tail_.empty()) {
                RecordContextChoice(last_committed_tail_.back(), raw_pinyin_, committed_text_);
            }
            UpdateContextTail(committed_text_);
        } else {
            committed_text_ = AsciiToWide(raw_pinyin_);
        }
        Reset();
        return KeyProcessResult::Committed;
    }

    if (key.vk_code >= '1' && key.vk_code <= '9') {
        const int32_t idx = static_cast<int32_t>(key.vk_code - '1');
        if (idx >= 0 && idx < static_cast<int32_t>(candidates_.size())) {
            committed_text_ = candidates_[idx].text;
            RecordUserChoice(raw_pinyin_, committed_text_);
            if (!last_committed_tail_.empty()) {
                RecordContextChoice(last_committed_tail_.back(), raw_pinyin_, committed_text_);
            }
            UpdateContextTail(committed_text_);
            Reset();
            return KeyProcessResult::Committed;
        }
    }

    return KeyProcessResult::NotHandled;
}

ipc::UiStateSnapshot RimeEngine::GetSnapshot() const {
    ipc::UiStateSnapshot snap;
    snap.preedit        = preedit_display_;
    snap.committed_text = committed_text_;
    snap.candidates     = candidates_;
    snap.active_index   = active_index_;
    snap.page_index     = page_index_;
    snap.page_count     = is_last_page_ ? (page_index_ + 1) : (page_index_ + 2);
    snap.is_last_page   = is_last_page_;
    snap.is_chinese     = is_chinese_;
    snap.is_composing   = !preedit_display_.empty() || !candidates_.empty();
    return snap;
}

void RimeEngine::ToggleMode() {
    SetMode(!is_chinese_);
}

void RimeEngine::SetMode(bool is_chinese) {
    is_chinese_ = is_chinese;
#ifdef LIUGUANG_HAS_RIME_HEADER
    if (rime_ready_ && rime_api_->set_option) {
        rime_api_->set_option(session_id_, "ascii_mode", !is_chinese_);
    }
#endif
    if (!is_chinese_) {
        Reset();
    }
}

void RimeEngine::Reset() {
#ifdef LIUGUANG_HAS_RIME_HEADER
    if (rime_ready_ && rime_api_->clear_composition) {
        rime_api_->clear_composition(session_id_);
    }
#endif
    raw_pinyin_.clear();
    preedit_display_.clear();
    candidates_.clear();
    cand_rime_indices_.clear();
    active_index_ = 0;
    page_index_   = 0;
    is_last_page_ = true;
}

void RimeEngine::Shutdown() {
#ifdef LIUGUANG_HAS_RIME_HEADER
    if (rime_ready_) {
        if (session_id_ && rime_api_->destroy_session) {
            rime_api_->destroy_session(session_id_);
            session_id_ = 0;
        }
        if (rime_api_->finalize) {
            rime_api_->finalize();
        }
        rime_api_   = nullptr;
        rime_ready_ = false;
    }
#endif
    raw_pinyin_.clear();
    preedit_display_.clear();
    candidates_.clear();
    cand_rime_indices_.clear();
    last_committed_tail_.clear();
    if (rime_module_) {
        FreeLibrary(rime_module_);
        rime_module_ = nullptr;
    }
    initialized_ = false;
}

} // namespace liuguang::engine
