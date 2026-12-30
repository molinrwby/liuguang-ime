#pragma once

#include <windows.h>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace liuguang::ipc {

inline constexpr const wchar_t* kPipeName = L"\\\\.\\pipe\\LiuguangIME_IPC_v1";
inline constexpr uint32_t kWireMagic = 0x4C47494Du; // 'LGIM'
inline constexpr uint32_t kWireVersion = 2u;

enum class MessageType : uint32_t {
    TestKeyDown   = 1,
    KeyDown       = 2,
    KeyUp         = 3,
    CaretUpdate   = 4,
    FocusChange   = 5,
    ToggleMode    = 6,
    StateResponse = 7
};

struct CaretRect {
    int32_t left   = 0;
    int32_t top    = 0;
    int32_t right  = 0;
    int32_t bottom = 0;
    bool    valid  = false;
};

struct KeyEventPayload {
    uint32_t vk_code     = 0;
    uint32_t scan_code   = 0;
    uint32_t modifiers   = 0; // Bitmask: 1=Shift, 2=Ctrl, 4=Alt, 8=Win
    bool     is_key_down = true;
    uint32_t pid         = 0;
};

struct CandidateItem {
    std::wstring text;
    std::wstring comment;
};

struct UiStateSnapshot {
    std::wstring               preedit;
    std::wstring               committed_text;
    std::vector<CandidateItem> candidates;
    int32_t                    active_index = 0;
    int32_t                    page_index   = 0;
    int32_t                    page_count   = 1;
    bool                       is_last_page = true;
    bool                       is_chinese   = true;
    bool                       is_composing = false;
    bool                       fx_paused    = false;
    CaretRect                  caret{};
    std::wstring               active_process;
};

struct PipeRequest {
    MessageType type      = MessageType::TestKeyDown;
    uint32_t    vk_code   = 0;
    uint32_t    modifiers = 0; // 1=Shift, 2=Ctrl, 4=Alt, 8=Win
    uint32_t    pid       = 0;
    uint8_t     has_focus = 0;
    CaretRect   caret{};
};

struct PipeResponse {
    bool         eaten         = false;
    bool         is_chinese    = true;
    bool         is_composing  = false;
    bool         is_game_guard = false;
    std::wstring committed_text;
    std::wstring preedit;
};

struct WireHeader {
    uint32_t    magic        = kWireMagic;
    uint32_t    version      = kWireVersion;
    MessageType type         = MessageType::StateResponse;
    uint32_t    payload_size = 0;
};

namespace detail {

inline void AppendBytes(std::vector<uint8_t>& buf, const void* data, size_t len) {
    if (len == 0) return;
    const size_t offset = buf.size();
    buf.resize(offset + len);
    std::memcpy(buf.data() + offset, data, len);
}

inline bool ConsumeBytes(const uint8_t* base, size_t total, size_t& pos, void* out, size_t len) {
    if (pos + len > total) return false;
    if (len > 0) std::memcpy(out, base + pos, len);
    pos += len;
    return true;
}

inline void AppendWide(std::vector<uint8_t>& buf, const std::wstring& s) {
    const uint32_t char_count = static_cast<uint32_t>(s.size());
    AppendBytes(buf, &char_count, sizeof(char_count));
    if (char_count > 0) {
        AppendBytes(buf, s.data(), char_count * sizeof(wchar_t));
    }
}

inline bool ConsumeWide(const uint8_t* base, size_t total, size_t& pos, std::wstring& out) {
    uint32_t char_count = 0;
    if (!ConsumeBytes(base, total, pos, &char_count, sizeof(char_count))) return false;
    if (char_count > 4096) return false;
    out.resize(char_count);
    if (char_count > 0) {
        if (!ConsumeBytes(base, total, pos, out.data(), char_count * sizeof(wchar_t))) return false;
    }
    return true;
}

inline bool ReadExact(HANDLE pipe, void* out, DWORD bytes) {
    uint8_t* dst = static_cast<uint8_t*>(out);
    DWORD total_read = 0;
    while (total_read < bytes) {
        DWORD chunk = 0;
        if (!ReadFile(pipe, dst + total_read, bytes - total_read, &chunk, nullptr) || chunk == 0) {
            return false;
        }
        total_read += chunk;
    }
    return true;
}

inline bool WriteExact(HANDLE pipe, const void* data, DWORD bytes) {
    const uint8_t* src = static_cast<const uint8_t*>(data);
    DWORD total_written = 0;
    while (total_written < bytes) {
        DWORD chunk = 0;
        if (!WriteFile(pipe, src + total_written, bytes - total_written, &chunk, nullptr) || chunk == 0) {
            return false;
        }
        total_written += chunk;
    }
    return true;
}

} // namespace detail

inline bool WriteRequest(HANDLE pipe, const PipeRequest& req) {
    std::vector<uint8_t> payload;
    payload.reserve(64);
    detail::AppendBytes(payload, &req.vk_code, sizeof(req.vk_code));
    detail::AppendBytes(payload, &req.modifiers, sizeof(req.modifiers));
    detail::AppendBytes(payload, &req.pid, sizeof(req.pid));
    detail::AppendBytes(payload, &req.has_focus, sizeof(req.has_focus));
    const uint8_t caret_valid = req.caret.valid ? 1u : 0u;
    detail::AppendBytes(payload, &caret_valid, sizeof(caret_valid));
    detail::AppendBytes(payload, &req.caret.left, sizeof(req.caret.left));
    detail::AppendBytes(payload, &req.caret.top, sizeof(req.caret.top));
    detail::AppendBytes(payload, &req.caret.right, sizeof(req.caret.right));
    detail::AppendBytes(payload, &req.caret.bottom, sizeof(req.caret.bottom));

    WireHeader hdr{};
    hdr.type         = req.type;
    hdr.payload_size = static_cast<uint32_t>(payload.size());

    std::vector<uint8_t> frame;
    frame.reserve(sizeof(hdr) + payload.size());
    detail::AppendBytes(frame, &hdr, sizeof(hdr));
    detail::AppendBytes(frame, payload.data(), payload.size());
    return detail::WriteExact(pipe, frame.data(), static_cast<DWORD>(frame.size()));
}

inline bool ReadRequest(HANDLE pipe, PipeRequest& out) {
    WireHeader hdr{};
    if (!detail::ReadExact(pipe, &hdr, sizeof(hdr))) return false;
    if (hdr.magic != kWireMagic || hdr.version != kWireVersion || hdr.payload_size > 16384) {
        return false;
    }
    std::vector<uint8_t> payload(hdr.payload_size);
    if (hdr.payload_size > 0 && !detail::ReadExact(pipe, payload.data(), hdr.payload_size)) {
        return false;
    }

    size_t pos = 0;
    uint8_t caret_valid = 0;
    out = PipeRequest{};
    out.type = hdr.type;
    if (!detail::ConsumeBytes(payload.data(), payload.size(), pos, &out.vk_code, sizeof(out.vk_code))) return false;
    if (!detail::ConsumeBytes(payload.data(), payload.size(), pos, &out.modifiers, sizeof(out.modifiers))) return false;
    if (!detail::ConsumeBytes(payload.data(), payload.size(), pos, &out.pid, sizeof(out.pid))) return false;
    if (!detail::ConsumeBytes(payload.data(), payload.size(), pos, &out.has_focus, sizeof(out.has_focus))) return false;
    if (!detail::ConsumeBytes(payload.data(), payload.size(), pos, &caret_valid, sizeof(caret_valid))) return false;
    if (!detail::ConsumeBytes(payload.data(), payload.size(), pos, &out.caret.left, sizeof(out.caret.left))) return false;
    if (!detail::ConsumeBytes(payload.data(), payload.size(), pos, &out.caret.top, sizeof(out.caret.top))) return false;
    if (!detail::ConsumeBytes(payload.data(), payload.size(), pos, &out.caret.right, sizeof(out.caret.right))) return false;
    if (!detail::ConsumeBytes(payload.data(), payload.size(), pos, &out.caret.bottom, sizeof(out.caret.bottom))) return false;
    out.caret.valid = (caret_valid != 0);
    return true;
}

inline bool WriteResponse(HANDLE pipe, const PipeResponse& resp) {
    std::vector<uint8_t> payload;
    payload.reserve(128);
    const uint8_t flags = static_cast<uint8_t>(
        (resp.eaten ? 1u : 0u) |
        (resp.is_chinese ? 2u : 0u) |
        (resp.is_composing ? 4u : 0u) |
        (resp.is_game_guard ? 8u : 0u)
    );
    detail::AppendBytes(payload, &flags, sizeof(flags));
    detail::AppendWide(payload, resp.committed_text);
    detail::AppendWide(payload, resp.preedit);

    WireHeader hdr{};
    hdr.type         = MessageType::StateResponse;
    hdr.payload_size = static_cast<uint32_t>(payload.size());

    std::vector<uint8_t> frame;
    frame.reserve(sizeof(hdr) + payload.size());
    detail::AppendBytes(frame, &hdr, sizeof(hdr));
    detail::AppendBytes(frame, payload.data(), payload.size());
    return detail::WriteExact(pipe, frame.data(), static_cast<DWORD>(frame.size()));
}

inline bool ReadResponse(HANDLE pipe, PipeResponse& out) {
    WireHeader hdr{};
    if (!detail::ReadExact(pipe, &hdr, sizeof(hdr))) return false;
    if (hdr.magic != kWireMagic || hdr.version != kWireVersion || hdr.payload_size > 32768) {
        return false;
    }
    std::vector<uint8_t> payload(hdr.payload_size);
    if (hdr.payload_size > 0 && !detail::ReadExact(pipe, payload.data(), hdr.payload_size)) {
        return false;
    }

    size_t pos = 0;
    uint8_t flags = 0;
    out = PipeResponse{};
    if (!detail::ConsumeBytes(payload.data(), payload.size(), pos, &flags, sizeof(flags))) return false;
    out.eaten         = (flags & 1u) != 0;
    out.is_chinese    = (flags & 2u) != 0;
    out.is_composing  = (flags & 4u) != 0;
    out.is_game_guard = (flags & 8u) != 0;
    if (!detail::ConsumeWide(payload.data(), payload.size(), pos, out.committed_text)) return false;
    if (!detail::ConsumeWide(payload.data(), payload.size(), pos, out.preedit)) return false;
    return true;
}

} // namespace liuguang::ipc
