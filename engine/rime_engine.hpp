#pragma once

#include "engine/ime_engine.hpp"
#include <windows.h>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#ifdef LIUGUANG_HAS_RIME_HEADER
#include <rime_api.h>
#endif

namespace liuguang::engine {

class RimeEngine final : public IImeEngine {
public:
    RimeEngine() = default;
    ~RimeEngine() override;

    bool Initialize(const std::wstring& dll_dir, const std::wstring& user_dir) override;
    KeyProcessResult ProcessKey(const ipc::KeyEventPayload& key) override;
    ipc::UiStateSnapshot GetSnapshot() const override;
    void ToggleMode() override;
    void SetMode(bool is_chinese) override;
    void Reset() override;
    void ClearContext() override;
    void Shutdown() override;

    bool UsingNativeRime() const { return rime_ready_; }
    const std::wstring& ActiveSchemaName() const { return schema_name_; }
    std::wstring EngineDisplayName() const override { return schema_name_; }

private:
    struct FreqEntry {
        uint32_t count     = 0;
        uint64_t last_tick = 0;
    };

    bool InitNativeRime(const std::wstring& dll_dir, const std::wstring& shared_dir_hint);
    KeyProcessResult ProcessKeyNative(const ipc::KeyEventPayload& key);
    KeyProcessResult ProcessKeyFallback(const ipc::KeyEventPayload& key);
    void RefreshNativeState();

    void LoadUserFreq();
    void SaveUserFreq() const;
    void LoadContextFreq();
    void SaveContextFreq() const;
    void RecordUserChoice(const std::string& input_key, const std::wstring& word);
    void RecordContextChoice(wchar_t prev_char, const std::string& input_key, const std::wstring& word);
    void RemoveUserChoice(const std::string& input_key, const std::wstring& word);
    void UpdateContextTail(const std::wstring& committed);
    std::string GetCurrentRawInput() const;

    void LoadFallbackDictionary();
    void RefreshFallbackCandidates();

    HMODULE rime_module_ = nullptr;
    bool initialized_    = false;
    bool rime_ready_     = false;
    bool is_chinese_     = true;

#ifdef LIUGUANG_HAS_RIME_HEADER
    RimeApi*      rime_api_   = nullptr;
    RimeSessionId session_id_ = 0;
#endif

    std::wstring schema_name_ = L"内置词库";
    std::wstring freq_file_path_;
    std::wstring ctx_file_path_;
    std::wstring last_committed_tail_;
    uint64_t     use_tick_ = 0;
    std::unordered_map<std::string, std::unordered_map<std::wstring, FreqEntry>> user_freq_;
    std::unordered_map<std::string, std::unordered_map<std::wstring, FreqEntry>> context_freq_;

    std::string  raw_pinyin_;
    std::wstring preedit_display_;
    std::wstring committed_text_;
    std::vector<ipc::CandidateItem> candidates_;
    std::vector<int32_t>            cand_rime_indices_;
    int32_t active_index_ = 0;
    int32_t page_index_   = 0;
    bool    is_last_page_ = true;

    std::unordered_map<std::string, std::vector<std::wstring>> fallback_dict_;
};

} // namespace liuguang::engine
