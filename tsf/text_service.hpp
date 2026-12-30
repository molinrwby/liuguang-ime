#pragma once

#include <windows.h>
#include <msctf.h>
#include <atomic>
#include <string>

#include "protocol/ipc_protocol.hpp"

// {9B8C2F40-41F5-4D17-9A1E-7C3F6D2B8101}
extern "C" const GUID CLSID_LiuguangTextService;
// {9B8C2F40-41F5-4D17-9A1E-7C3F6D2B8102}
extern "C" const GUID GUID_LiuguangProfile;

namespace liuguang::tsf {

class LiuguangTextService final
    : public ITfTextInputProcessorEx
    , public ITfKeyEventSink
    , public ITfCompositionSink
    , public ITfTextLayoutSink
    , public ITfThreadMgrEventSink {
public:
    LiuguangTextService();
    ~LiuguangTextService();

    // IUnknown
    STDMETHODIMP QueryInterface(REFIID riid, void** ppvObj) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    // ITfTextInputProcessor
    STDMETHODIMP Activate(ITfThreadMgr* ptim, TfClientId tid) override;
    STDMETHODIMP Deactivate() override;

    // ITfTextInputProcessorEx
    STDMETHODIMP ActivateEx(ITfThreadMgr* ptim, TfClientId tid, DWORD dwFlags) override;

    // ITfKeyEventSink
    STDMETHODIMP OnSetFocus(BOOL fForeground) override;
    STDMETHODIMP OnTestKeyDown(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten) override;
    STDMETHODIMP OnTestKeyUp(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten) override;
    STDMETHODIMP OnKeyDown(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten) override;
    STDMETHODIMP OnKeyUp(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten) override;
    STDMETHODIMP OnPreservedKey(ITfContext* pic, REFGUID rguid, BOOL* pfEaten) override;

    // ITfCompositionSink
    STDMETHODIMP OnCompositionTerminated(TfEditCookie ecWrite, ITfComposition* pComposition) override;

    // ITfTextLayoutSink
    STDMETHODIMP OnLayoutChange(ITfContext* pic, TfLayoutCode lcode, ITfContextView* pView) override;

    // ITfThreadMgrEventSink
    STDMETHODIMP OnInitDocumentMgr(ITfDocumentMgr* pdim) override;
    STDMETHODIMP OnUninitDocumentMgr(ITfDocumentMgr* pdim) override;
    STDMETHODIMP OnSetFocus(ITfDocumentMgr* pdimFocus, ITfDocumentMgr* pdimPrevFocus) override;
    STDMETHODIMP OnPushContext(ITfContext* pic) override;
    STDMETHODIMP OnPopContext(ITfContext* pic) override;

    // Internal composition helpers used by EditSession classes
    ITfComposition* GetComposition() const { return composition_; }
    void SetComposition(ITfComposition* comp);
    void ClearCompositionRef();

private:
    static uint32_t QueryModifiers();
    void AdviseLayoutSink(ITfContext* pic);
    void UnadviseLayoutSink();
    ipc::CaretRect QueryCaretFallback();
    ipc::CaretRect QueryCaretViaTsf(ITfContext* pic);
    void ApplyServerResult(ITfContext* pic, const ipc::PipeResponse& resp);

    std::atomic<ULONG> ref_count_{1};
    ITfThreadMgr*      thread_mgr_            = nullptr;
    TfClientId         client_id_             = TF_CLIENTID_NULL;
    ITfComposition*    composition_           = nullptr;
    ITfContext*        layout_ctx_            = nullptr;
    DWORD              layout_sink_cookie_    = TF_INVALID_COOKIE;
    DWORD              thread_mgr_sink_cookie_= TF_INVALID_COOKIE;
    bool               shift_down_            = false;
    bool               shift_combo_used_      = false;
};

} // namespace liuguang::tsf
