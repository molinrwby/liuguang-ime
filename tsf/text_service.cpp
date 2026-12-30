#include "tsf/text_service.hpp"
#include "tsf/ipc_client.hpp"

// {9B8C2F40-41F5-4D17-9A1E-7C3F6D2B8101}
extern "C" const GUID CLSID_LiuguangTextService = {
    0x9b8c2f40, 0x41f5, 0x4d17, {0x9a, 0x1e, 0x7c, 0x3f, 0x6d, 0x2b, 0x81, 0x01}
};

// {9B8C2F40-41F5-4D17-9A1E-7C3F6D2B8102}
extern "C" const GUID GUID_LiuguangProfile = {
    0x9b8c2f40, 0x41f5, 0x4d17, {0x9a, 0x1e, 0x7c, 0x3f, 0x6d, 0x2b, 0x81, 0x02}
};

namespace liuguang::tsf {

namespace {

template <typename T>
void SafeRelease(T*& ptr) {
    if (ptr) {
        ptr->Release();
        ptr = nullptr;
    }
}

void CollapseSelectionToEnd(TfEditCookie ec, ITfContext* pic, ITfRange* range) {
    if (!pic || !range) return;
    range->Collapse(ec, TF_ANCHOR_END);
    TF_SELECTION sel{};
    sel.range = range;
    sel.style.ase = TF_AE_NONE;
    sel.style.fInterimChar = FALSE;
    pic->SetSelection(ec, 1, &sel);
}

// EditSession that reads the screen bounding rect of the current selection / caret.
class CaretQuerySession final : public ITfEditSession {
public:
    CaretQuerySession(ITfContext* ctx, ITfComposition* comp)
        : ctx_(ctx), comp_(comp) {
        if (ctx_) ctx_->AddRef();
        if (comp_) comp_->AddRef();
    }
    ~CaretQuerySession() {
        SafeRelease(comp_);
        SafeRelease(ctx_);
    }

    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_INVALIDARG;
        *ppv = nullptr;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfEditSession)) {
            *ppv = static_cast<ITfEditSession*>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++ref_; }
    STDMETHODIMP_(ULONG) Release() override {
        const ULONG c = --ref_;
        if (c == 0) delete this;
        return c;
    }

    STDMETHODIMP DoEditSession(TfEditCookie ec) override {
        if (!ctx_) return E_FAIL;

        ITfContextView* view = nullptr;
        if (FAILED(ctx_->GetActiveView(&view)) || !view) return E_FAIL;

        ITfRange* range = nullptr;
        if (comp_) {
            comp_->GetRange(&range);
        }
        if (!range) {
            TF_SELECTION sel{};
            ULONG fetched = 0;
            if (SUCCEEDED(ctx_->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &sel, &fetched)) && fetched > 0) {
                range = sel.range;
            }
        }

        if (range) {
            RECT rc{};
            BOOL clipped = FALSE;
            if (SUCCEEDED(view->GetTextExt(ec, range, &rc, &clipped))) {
                if (rc.bottom > rc.top) {
                    result_.left   = rc.left;
                    result_.top    = rc.top;
                    result_.right  = rc.right;
                    result_.bottom = rc.bottom;
                    result_.valid  = true;
                }
            }
            SafeRelease(range);
        }

        SafeRelease(view);
        return S_OK;
    }

    ipc::CaretRect GetResult() const { return result_; }

private:
    std::atomic<ULONG> ref_{1};
    ITfContext*        ctx_  = nullptr;
    ITfComposition*    comp_ = nullptr;
    ipc::CaretRect     result_{};
};

// EditSession that commits final text and/or updates inline composition preedit.
class ApplyTextSession final : public ITfEditSession {
public:
    ApplyTextSession(LiuguangTextService* svc, ITfContext* ctx, std::wstring committed, std::wstring preedit, bool keep_composing)
        : svc_(svc), ctx_(ctx), committed_(std::move(committed)), preedit_(std::move(preedit)), keep_composing_(keep_composing) {
        if (svc_) svc_->AddRef();
        if (ctx_) ctx_->AddRef();
    }
    ~ApplyTextSession() {
        SafeRelease(ctx_);
        SafeRelease(svc_);
    }

    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_INVALIDARG;
        *ppv = nullptr;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfEditSession)) {
            *ppv = static_cast<ITfEditSession*>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++ref_; }
    STDMETHODIMP_(ULONG) Release() override {
        const ULONG c = --ref_;
        if (c == 0) delete this;
        return c;
    }

    STDMETHODIMP DoEditSession(TfEditCookie ec) override {
        if (!svc_ || !ctx_) return E_FAIL;

        ITfComposition* comp = svc_->GetComposition();

        // 1. Handle committed text (replace active composition or insert at selection)
        if (!committed_.empty()) {
            if (comp) {
                ITfRange* range = nullptr;
                if (SUCCEEDED(comp->GetRange(&range)) && range) {
                    range->SetText(ec, 0, committed_.c_str(), static_cast<LONG>(committed_.size()));
                    CollapseSelectionToEnd(ec, ctx_, range);
                    ITfContextView* view = nullptr;
                    if (SUCCEEDED(ctx_->GetActiveView(&view)) && view) {
                        RECT rc{};
                        BOOL clipped = FALSE;
                        if (SUCCEEDED(view->GetTextExt(ec, range, &rc, &clipped)) && rc.bottom > rc.top) {
                            caret_.left   = rc.left;
                            caret_.top    = rc.top;
                            caret_.right  = rc.right;
                            caret_.bottom = rc.bottom;
                            caret_.valid  = true;
                        }
                        SafeRelease(view);
                    }
                    SafeRelease(range);
                }
                comp->EndComposition(ec);
                svc_->ClearCompositionRef();
                comp = nullptr;
            } else {
                ITfInsertAtSelection* insert = nullptr;
                if (SUCCEEDED(ctx_->QueryInterface(IID_ITfInsertAtSelection, reinterpret_cast<void**>(&insert))) && insert) {
                    ITfRange* range = nullptr;
                    if (SUCCEEDED(insert->InsertTextAtSelection(ec, 0, committed_.c_str(), static_cast<LONG>(committed_.size()), &range)) && range) {
                        CollapseSelectionToEnd(ec, ctx_, range);
                        ITfContextView* view = nullptr;
                        if (SUCCEEDED(ctx_->GetActiveView(&view)) && view) {
                            RECT rc{};
                            BOOL clipped = FALSE;
                            if (SUCCEEDED(view->GetTextExt(ec, range, &rc, &clipped)) && rc.bottom > rc.top) {
                                caret_.left   = rc.left;
                                caret_.top    = rc.top;
                                caret_.right  = rc.right;
                                caret_.bottom = rc.bottom;
                                caret_.valid  = true;
                            }
                            SafeRelease(view);
                        }
                        SafeRelease(range);
                    }
                    SafeRelease(insert);
                }
            }
        }

        // 2. Handle ongoing composition preedit
        if (keep_composing_ && !preedit_.empty()) {
            if (!comp) {
                ITfContextComposition* ctx_comp = nullptr;
                ITfInsertAtSelection* insert = nullptr;
                if (SUCCEEDED(ctx_->QueryInterface(IID_ITfContextComposition, reinterpret_cast<void**>(&ctx_comp))) &&
                    SUCCEEDED(ctx_->QueryInterface(IID_ITfInsertAtSelection, reinterpret_cast<void**>(&insert)))) {
                    ITfRange* sel_range = nullptr;
                    if (SUCCEEDED(insert->InsertTextAtSelection(ec, TF_IAS_QUERYONLY, nullptr, 0, &sel_range)) && sel_range) {
                        ITfComposition* new_comp = nullptr;
                        if (SUCCEEDED(ctx_comp->StartComposition(ec, sel_range, static_cast<ITfCompositionSink*>(svc_), &new_comp)) && new_comp) {
                            svc_->SetComposition(new_comp);
                            comp = new_comp;
                        }
                        SafeRelease(sel_range);
                    }
                }
                SafeRelease(insert);
                SafeRelease(ctx_comp);
            }

            if (comp) {
                ITfRange* range = nullptr;
                if (SUCCEEDED(comp->GetRange(&range)) && range) {
                    range->SetText(ec, 0, preedit_.c_str(), static_cast<LONG>(preedit_.size()));
                    // Capture full non-empty composition rect BEFORE collapsing:
                    // rc_comp.left anchors the candidate bar; rc_comp.right is the exact live caret tip
                    // across Win11 Notepad / RichEdit / Chrome / VS Code.
                    ITfContextView* view = nullptr;
                    if (SUCCEEDED(ctx_->GetActiveView(&view)) && view) {
                        RECT rc_comp{};
                        BOOL clipped = FALSE;
                        if (SUCCEEDED(view->GetTextExt(ec, range, &rc_comp, &clipped)) && rc_comp.bottom > rc_comp.top) {
                            caret_.left   = rc_comp.left;
                            caret_.top    = rc_comp.top;
                            caret_.right  = rc_comp.right;
                            caret_.bottom = rc_comp.bottom;
                            caret_.valid  = true;
                        }
                        SafeRelease(view);
                    }
                    CollapseSelectionToEnd(ec, ctx_, range);
                    SafeRelease(range);
                }
            }
        } else if (comp) {
            ITfRange* range = nullptr;
            if (SUCCEEDED(comp->GetRange(&range)) && range) {
                range->SetText(ec, 0, L"", 0);
                CollapseSelectionToEnd(ec, ctx_, range);
                ITfContextView* view = nullptr;
                if (SUCCEEDED(ctx_->GetActiveView(&view)) && view) {
                    RECT rc{};
                    BOOL clipped = FALSE;
                    if (SUCCEEDED(view->GetTextExt(ec, range, &rc, &clipped)) && rc.bottom > rc.top) {
                        caret_.left   = rc.left;
                        caret_.top    = rc.top;
                        caret_.right  = rc.right;
                        caret_.bottom = rc.bottom;
                        caret_.valid  = true;
                    }
                    SafeRelease(view);
                }
                SafeRelease(range);
            }
            comp->EndComposition(ec);
            svc_->ClearCompositionRef();
        }

        return S_OK;
    }

    ipc::CaretRect GetCaret() const { return caret_; }

private:
    std::atomic<ULONG>   ref_{1};
    LiuguangTextService* svc_ = nullptr;
    ITfContext*          ctx_ = nullptr;
    std::wstring         committed_;
    std::wstring         preedit_;
    bool                 keep_composing_ = false;
    ipc::CaretRect       caret_{};
};

} // namespace

LiuguangTextService::LiuguangTextService() = default;

LiuguangTextService::~LiuguangTextService() {
    UnadviseLayoutSink();
    ClearCompositionRef();
    SafeRelease(thread_mgr_);
}

void LiuguangTextService::AdviseLayoutSink(ITfContext* pic) {
    if (layout_ctx_ == pic && layout_sink_cookie_ != TF_INVALID_COOKIE) {
        return;
    }
    UnadviseLayoutSink();
    if (!pic) return;

    ITfSource* src = nullptr;
    if (SUCCEEDED(pic->QueryInterface(IID_ITfSource, reinterpret_cast<void**>(&src))) && src) {
        DWORD cookie = TF_INVALID_COOKIE;
        if (SUCCEEDED(src->AdviseSink(IID_ITfTextLayoutSink, static_cast<ITfTextLayoutSink*>(this), &cookie))) {
            layout_ctx_ = pic;
            layout_ctx_->AddRef();
            layout_sink_cookie_ = cookie;
        }
        SafeRelease(src);
    }
}

void LiuguangTextService::UnadviseLayoutSink() {
    if (layout_ctx_ && layout_sink_cookie_ != TF_INVALID_COOKIE) {
        ITfSource* src = nullptr;
        if (SUCCEEDED(layout_ctx_->QueryInterface(IID_ITfSource, reinterpret_cast<void**>(&src))) && src) {
            src->UnadviseSink(layout_sink_cookie_);
            SafeRelease(src);
        }
    }
    layout_sink_cookie_ = TF_INVALID_COOKIE;
    SafeRelease(layout_ctx_);
}

void LiuguangTextService::SetComposition(ITfComposition* comp) {
    if (composition_ == comp) return;
    SafeRelease(composition_);
    composition_ = comp;
    if (composition_) composition_->AddRef();
}

void LiuguangTextService::ClearCompositionRef() {
    SafeRelease(composition_);
}

uint32_t LiuguangTextService::QueryModifiers() {
    uint32_t mods = 0;
    if (GetKeyState(VK_SHIFT) & 0x8000)   mods |= 1u;
    if (GetKeyState(VK_CONTROL) & 0x8000) mods |= 2u;
    if (GetKeyState(VK_MENU) & 0x8000)    mods |= 4u;
    if ((GetKeyState(VK_LWIN) & 0x8000) || (GetKeyState(VK_RWIN) & 0x8000)) mods |= 8u;
    return mods;
}

ipc::CaretRect LiuguangTextService::QueryCaretFallback() {
    ipc::CaretRect cr{};
    GUITHREADINFO gti{};
    gti.cbSize = sizeof(gti);
    if (GetGUIThreadInfo(0, &gti) && gti.hwndCaret) {
        POINT pt_tl{gti.rcCaret.left, gti.rcCaret.top};
        POINT pt_br{gti.rcCaret.right, gti.rcCaret.bottom};
        ClientToScreen(gti.hwndCaret, &pt_tl);
        ClientToScreen(gti.hwndCaret, &pt_br);
        if (pt_br.y > pt_tl.y) {
            cr.left   = pt_tl.x;
            cr.top    = pt_tl.y;
            cr.right  = pt_br.x;
            cr.bottom = pt_br.y;
            cr.valid  = true;
        }
    }
    return cr;
}

ipc::CaretRect LiuguangTextService::QueryCaretViaTsf(ITfContext* pic) {
    if (pic && client_id_ != TF_CLIENTID_NULL) {
        auto* session = new (std::nothrow) CaretQuerySession(pic, composition_);
        if (session) {
            HRESULT hr_session = E_FAIL;
            pic->RequestEditSession(client_id_, session, TF_ES_SYNC | TF_ES_READ, &hr_session);
            ipc::CaretRect res = session->GetResult();
            session->Release();
            if (res.valid) {
                if (composition_ && res.right <= res.left) {
                    const ipc::CaretRect fb = QueryCaretFallback();
                    if (fb.valid && fb.right > res.left) {
                        res.right = fb.right;
                    }
                }
                return res;
            }
        }
    }
    return QueryCaretFallback();
}

void LiuguangTextService::ApplyServerResult(ITfContext* pic, const ipc::PipeResponse& resp) {
    if (!pic || client_id_ == TF_CLIENTID_NULL) return;

    auto* session = new (std::nothrow) ApplyTextSession(
        this, pic, resp.committed_text, resp.preedit, resp.is_composing
    );
    if (!session) return;

    HRESULT hr_session = E_FAIL;
    HRESULT hr = pic->RequestEditSession(client_id_, session, TF_ES_SYNC | TF_ES_READWRITE, &hr_session);
    if (FAILED(hr) || hr_session == TF_E_SYNCHRONOUS) {
        // Apps with pending async locks (Chromium/Electron/Qt) may reject sync edit sessions.
        pic->RequestEditSession(client_id_, session, TF_ES_ASYNCDONTCARE | TF_ES_READWRITE, &hr_session);
    }
    const ipc::CaretRect updated_caret = session->GetCaret();
    session->Release();

    // During active composition, skip sending the immediate pre-layout CaretUpdate
    // (Chromium/Electron/Qt return a stale 1st-char width); OnLayoutChange & next KeyDown provide the true width.
    if (updated_caret.valid && !resp.is_composing) {
        ipc::PipeRequest creq{};
        creq.type  = ipc::MessageType::CaretUpdate;
        creq.pid   = GetCurrentProcessId();
        creq.caret = updated_caret;
        ipc::PipeResponse dummy{};
        IpcClient::Send(creq, dummy);
    }
}

STDMETHODIMP LiuguangTextService::QueryInterface(REFIID riid, void** ppvObj) {
    if (!ppvObj) return E_INVALIDARG;
    *ppvObj = nullptr;

    if (IsEqualIID(riid, IID_IUnknown) ||
        IsEqualIID(riid, IID_ITfTextInputProcessor) ||
        IsEqualIID(riid, IID_ITfTextInputProcessorEx)) {
        *ppvObj = static_cast<ITfTextInputProcessorEx*>(this);
    } else if (IsEqualIID(riid, IID_ITfKeyEventSink)) {
        *ppvObj = static_cast<ITfKeyEventSink*>(this);
    } else if (IsEqualIID(riid, IID_ITfCompositionSink)) {
        *ppvObj = static_cast<ITfCompositionSink*>(this);
    } else if (IsEqualIID(riid, IID_ITfTextLayoutSink)) {
        *ppvObj = static_cast<ITfTextLayoutSink*>(this);
    } else if (IsEqualIID(riid, IID_ITfThreadMgrEventSink)) {
        *ppvObj = static_cast<ITfThreadMgrEventSink*>(this);
    }

    if (*ppvObj) {
        AddRef();
        return S_OK;
    }
    return E_NOINTERFACE;
}

STDMETHODIMP_(ULONG) LiuguangTextService::AddRef() {
    return ++ref_count_;
}

STDMETHODIMP_(ULONG) LiuguangTextService::Release() {
    const ULONG count = --ref_count_;
    if (count == 0) {
        delete this;
    }
    return count;
}

STDMETHODIMP LiuguangTextService::Activate(ITfThreadMgr* ptim, TfClientId tid) {
    return ActivateEx(ptim, tid, 0);
}

STDMETHODIMP LiuguangTextService::ActivateEx(ITfThreadMgr* ptim, TfClientId tid, DWORD /*dwFlags*/) {
    if (!ptim) return E_INVALIDARG;
    thread_mgr_ = ptim;
    thread_mgr_->AddRef();
    client_id_ = tid;

    ITfKeystrokeMgr* keystroke_mgr = nullptr;
    if (SUCCEEDED(thread_mgr_->QueryInterface(IID_ITfKeystrokeMgr, reinterpret_cast<void**>(&keystroke_mgr)))) {
        keystroke_mgr->AdviseKeyEventSink(client_id_, static_cast<ITfKeyEventSink*>(this), TRUE);
        keystroke_mgr->Release();
    }

    // Inform Windows / Chromium / Electron / Qt that this Chinese IME is open and active
    ITfCompartmentMgr* comp_mgr = nullptr;
    if (SUCCEEDED(thread_mgr_->QueryInterface(IID_ITfCompartmentMgr, reinterpret_cast<void**>(&comp_mgr))) && comp_mgr) {
        ITfCompartment* open_close = nullptr;
        if (SUCCEEDED(comp_mgr->GetCompartment(GUID_COMPARTMENT_KEYBOARD_OPENCLOSE, &open_close)) && open_close) {
            VARIANT var{};
            VariantInit(&var);
            var.vt   = VT_I4;
            var.lVal = 1;
            open_close->SetValue(client_id_, &var);
            SafeRelease(open_close);
        }
        SafeRelease(comp_mgr);
    }

    ITfSource* src = nullptr;
    if (SUCCEEDED(thread_mgr_->QueryInterface(IID_ITfSource, reinterpret_cast<void**>(&src))) && src) {
        src->AdviseSink(IID_ITfThreadMgrEventSink, static_cast<ITfThreadMgrEventSink*>(this), &thread_mgr_sink_cookie_);
        SafeRelease(src);
    }

    ITfDocumentMgr* doc_mgr = nullptr;
    if (SUCCEEDED(thread_mgr_->GetFocus(&doc_mgr)) && doc_mgr) {
        ITfContext* ctx = nullptr;
        if (SUCCEEDED(doc_mgr->GetTop(&ctx)) && ctx) {
            AdviseLayoutSink(ctx);
            SafeRelease(ctx);
        }
        SafeRelease(doc_mgr);
    }
    return S_OK;
}

STDMETHODIMP LiuguangTextService::Deactivate() {
    UnadviseLayoutSink();
    ClearCompositionRef();
    if (thread_mgr_) {
        if (thread_mgr_sink_cookie_ != TF_INVALID_COOKIE) {
            ITfSource* src = nullptr;
            if (SUCCEEDED(thread_mgr_->QueryInterface(IID_ITfSource, reinterpret_cast<void**>(&src))) && src) {
                src->UnadviseSink(thread_mgr_sink_cookie_);
                SafeRelease(src);
            }
            thread_mgr_sink_cookie_ = TF_INVALID_COOKIE;
        }
        ITfKeystrokeMgr* keystroke_mgr = nullptr;
        if (SUCCEEDED(thread_mgr_->QueryInterface(IID_ITfKeystrokeMgr, reinterpret_cast<void**>(&keystroke_mgr)))) {
            keystroke_mgr->UnadviseKeyEventSink(client_id_);
            keystroke_mgr->Release();
        }
        SafeRelease(thread_mgr_);
    }
    client_id_ = TF_CLIENTID_NULL;
    return S_OK;
}

STDMETHODIMP LiuguangTextService::OnSetFocus(BOOL fForeground) {
    ipc::PipeRequest req{};
    req.type      = ipc::MessageType::FocusChange;
    req.pid       = GetCurrentProcessId();
    req.has_focus = fForeground ? 1u : 0u;
    ipc::PipeResponse resp{};
    IpcClient::Send(req, resp);
    return S_OK;
}

STDMETHODIMP LiuguangTextService::OnTestKeyDown(ITfContext* /*pic*/, WPARAM wParam, LPARAM /*lParam*/, BOOL* pfEaten) {
    if (!pfEaten) return E_INVALIDARG;
    *pfEaten = FALSE;

    // Never swallow Shift down so Shift+Letter / Shift+Click / games stay 100% native
    if (wParam == VK_SHIFT || wParam == VK_LSHIFT || wParam == VK_RSHIFT) {
        shift_down_ = true;
        shift_combo_used_ = false;
        return S_OK;
    }
    if (shift_down_) {
        shift_combo_used_ = true;
    }

    ipc::PipeRequest req{};
    req.type      = ipc::MessageType::TestKeyDown;
    req.vk_code   = static_cast<uint32_t>(wParam);
    req.modifiers = QueryModifiers();
    req.pid       = GetCurrentProcessId();

    ipc::PipeResponse resp{};
    if (!IpcClient::Send(req, resp)) {
        return S_OK; // Server offline -> pass straight through
    }

    if (resp.is_game_guard) {
        return S_OK;
    }
    *pfEaten = resp.eaten ? TRUE : FALSE;
    return S_OK;
}

STDMETHODIMP LiuguangTextService::OnTestKeyUp(ITfContext* pic, WPARAM wParam, LPARAM /*lParam*/, BOOL* pfEaten) {
    if (!pfEaten) return E_INVALIDARG;
    *pfEaten = FALSE;

    if (wParam == VK_SHIFT || wParam == VK_LSHIFT || wParam == VK_RSHIFT) {
        // Solo Shift tap toggle is handled cleanly by liuguang_server.exe (works across Electron/Chromium/Qt too).
        shift_down_ = false;
        shift_combo_used_ = false;
        return S_OK;
    }

    // Track caret smoothly on non-eaten keys too (English typing, Backspace, Enter, Arrow keys)
    if (pic) {
        const ipc::CaretRect cr = QueryCaretViaTsf(pic);
        if (cr.valid) {
            ipc::PipeRequest creq{};
            creq.type  = ipc::MessageType::CaretUpdate;
            creq.pid   = GetCurrentProcessId();
            creq.caret = cr;
            ipc::PipeResponse dummy{};
            IpcClient::Send(creq, dummy);
        }
    }
    return S_OK;
}

STDMETHODIMP LiuguangTextService::OnKeyDown(ITfContext* pic, WPARAM wParam, LPARAM /*lParam*/, BOOL* pfEaten) {
    if (!pfEaten) return E_INVALIDARG;
    *pfEaten = FALSE;

    AdviseLayoutSink(pic);

    ipc::PipeRequest req{};
    req.type      = ipc::MessageType::KeyDown;
    req.vk_code   = static_cast<uint32_t>(wParam);
    req.modifiers = QueryModifiers();
    req.pid       = GetCurrentProcessId();
    // Only send pre-edit caret before starting a composition; once composing,
    // wait for the post-edit / OnLayoutChange rect so the cursor never snaps backward.
    if (!composition_) {
        req.caret = QueryCaretViaTsf(pic);
    }

    ipc::PipeResponse resp{};
    if (!IpcClient::Send(req, resp) || resp.is_game_guard) {
        return S_OK;
    }

    if (resp.eaten || !resp.committed_text.empty() || resp.is_composing || composition_) {
        ApplyServerResult(pic, resp);
    }

    *pfEaten = resp.eaten ? TRUE : FALSE;
    return S_OK;
}

STDMETHODIMP LiuguangTextService::OnKeyUp(ITfContext* /*pic*/, WPARAM /*wParam*/, LPARAM /*lParam*/, BOOL* pfEaten) {
    if (!pfEaten) return E_INVALIDARG;
    *pfEaten = FALSE;
    return S_OK;
}

STDMETHODIMP LiuguangTextService::OnPreservedKey(ITfContext* /*pic*/, REFGUID /*rguid*/, BOOL* pfEaten) {
    if (!pfEaten) return E_INVALIDARG;
    *pfEaten = FALSE;
    return S_OK;
}

STDMETHODIMP LiuguangTextService::OnCompositionTerminated(TfEditCookie /*ecWrite*/, ITfComposition* /*pComposition*/) {
    ClearCompositionRef();
    return S_OK;
}

STDMETHODIMP LiuguangTextService::OnLayoutChange(ITfContext* pic, TfLayoutCode lcode, ITfContextView* /*pView*/) {
    if (lcode == TF_LC_CHANGE && pic) {
        const ipc::CaretRect cr = QueryCaretViaTsf(pic);
        if (cr.valid) {
            ipc::PipeRequest creq{};
            creq.type  = ipc::MessageType::CaretUpdate;
            creq.pid   = GetCurrentProcessId();
            creq.caret = cr;
            ipc::PipeResponse dummy{};
            IpcClient::Send(creq, dummy);
        }
    }
    return S_OK;
}

STDMETHODIMP LiuguangTextService::OnInitDocumentMgr(ITfDocumentMgr* /*pdim*/) {
    return S_OK;
}

STDMETHODIMP LiuguangTextService::OnUninitDocumentMgr(ITfDocumentMgr* /*pdim*/) {
    return S_OK;
}

STDMETHODIMP LiuguangTextService::OnSetFocus(ITfDocumentMgr* pdimFocus, ITfDocumentMgr* /*pdimPrevFocus*/) {
    if (pdimFocus) {
        ITfContext* ctx = nullptr;
        if (SUCCEEDED(pdimFocus->GetTop(&ctx)) && ctx) {
            AdviseLayoutSink(ctx);
            SafeRelease(ctx);
        }
    } else {
        UnadviseLayoutSink();
    }
    return S_OK;
}

STDMETHODIMP LiuguangTextService::OnPushContext(ITfContext* pic) {
    AdviseLayoutSink(pic);
    return S_OK;
}

STDMETHODIMP LiuguangTextService::OnPopContext(ITfContext* /*pic*/) {
    return S_OK;
}

} // namespace liuguang::tsf
