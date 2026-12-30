#include <windows.h>
#include <msctf.h>
#include <olectl.h>
#include <atomic>
#include <string>

#include "tsf/text_service.hpp"

namespace {

HINSTANCE          g_instance  = nullptr;
std::atomic<LONG>  g_dll_refs{0};

constexpr LANGID   kZhCnLangId = MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_SIMPLIFIED);
constexpr const wchar_t* kDisplayName = L"流光蓝紫";

// Windows 10/11 AppContainer / Notepad / Edge / Start Menu TSF capability GUIDs
const GUID kCatImmersiveSupport = {
    0x13a016df, 0x560b, 0x46cd, {0x94, 0x7a, 0x4c, 0x3a, 0xf1, 0xe0, 0xe3, 0x5d}
};
const GUID kCatSystraySupport = {
    0x25504fb4, 0x7bab, 0x4bc1, {0x9c, 0x69, 0xcf, 0x81, 0x89, 0x0f, 0x0e, 0xf5}
};
const GUID kCatUiElementEnabled = {
    0x49d2f9ce, 0x1f5e, 0x11d7, {0xa6, 0xd3, 0x00, 0x06, 0x5b, 0x84, 0x43, 0x5c}
};

class ClassFactory final : public IClassFactory {
public:
    ClassFactory() { ++g_dll_refs; }
    ~ClassFactory() { --g_dll_refs; }

    STDMETHODIMP QueryInterface(REFIID riid, void** ppvObj) override {
        if (!ppvObj) return E_INVALIDARG;
        *ppvObj = nullptr;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IClassFactory)) {
            *ppvObj = static_cast<IClassFactory*>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }

    STDMETHODIMP_(ULONG) AddRef() override { return ++ref_count_; }

    STDMETHODIMP_(ULONG) Release() override {
        const ULONG count = --ref_count_;
        if (count == 0) delete this;
        return count;
    }

    STDMETHODIMP CreateInstance(IUnknown* pUnkOuter, REFIID riid, void** ppvObj) override {
        if (pUnkOuter) return CLASS_E_NOAGGREGATION;
        auto* svc = new (std::nothrow) liuguang::tsf::LiuguangTextService();
        if (!svc) return E_OUTOFMEMORY;
        const HRESULT hr = svc->QueryInterface(riid, ppvObj);
        svc->Release();
        return hr;
    }

    STDMETHODIMP LockServer(BOOL fLock) override {
        if (fLock) ++g_dll_refs;
        else --g_dll_refs;
        return S_OK;
    }

private:
    std::atomic<ULONG> ref_count_{1};
};

} // namespace

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID) {
    if (ul_reason_for_call == DLL_PROCESS_ATTACH) {
        g_instance = hModule;
        DisableThreadLibraryCalls(hModule);
    }
    return TRUE;
}

STDAPI DllGetClassObject(REFCLSID rclsid, REFIID riid, void** ppv) {
    if (!IsEqualCLSID(rclsid, CLSID_LiuguangTextService)) {
        return CLASS_E_CLASSNOTAVAILABLE;
    }
    auto* factory = new (std::nothrow) ClassFactory();
    if (!factory) return E_OUTOFMEMORY;
    const HRESULT hr = factory->QueryInterface(riid, ppv);
    factory->Release();
    return hr;
}

STDAPI DllCanUnloadNow() {
    return (g_dll_refs.load() == 0) ? S_OK : S_FALSE;
}

STDAPI DllRegisterServer() {
    wchar_t clsid_str[64]{};
    StringFromGUID2(CLSID_LiuguangTextService, clsid_str, 64);

    std::wstring key_path = std::wstring(L"CLSID\\") + clsid_str;
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(HKEY_CLASSES_ROOT, key_path.c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) {
        return SELFREG_E_CLASS;
    }
    RegSetValueExW(hKey, nullptr, 0, REG_SZ, reinterpret_cast<const BYTE*>(kDisplayName), static_cast<DWORD>((wcslen(kDisplayName) + 1) * sizeof(wchar_t)));
    RegCloseKey(hKey);

    wchar_t module_path[MAX_PATH]{};
    GetModuleFileNameW(g_instance, module_path, MAX_PATH);
    std::wstring inproc_path = key_path + L"\\InProcServer32";
    if (RegCreateKeyExW(HKEY_CLASSES_ROOT, inproc_path.c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) {
        return SELFREG_E_CLASS;
    }
    RegSetValueExW(hKey, nullptr, 0, REG_SZ, reinterpret_cast<const BYTE*>(module_path), static_cast<DWORD>((wcslen(module_path) + 1) * sizeof(wchar_t)));
    const wchar_t* model = L"Apartment";
    RegSetValueExW(hKey, L"ThreadingModel", 0, REG_SZ, reinterpret_cast<const BYTE*>(model), static_cast<DWORD>((wcslen(model) + 1) * sizeof(wchar_t)));
    RegCloseKey(hKey);

    // Register TSF keyboard profile so Windows Win+Space lists 流光蓝紫
    ITfInputProcessorProfiles* profiles = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_TF_InputProcessorProfiles, nullptr, CLSCTX_INPROC_SERVER, IID_ITfInputProcessorProfiles, reinterpret_cast<void**>(&profiles))) && profiles) {
        profiles->Register(CLSID_LiuguangTextService);
        profiles->AddLanguageProfile(
            CLSID_LiuguangTextService,
            kZhCnLangId,
            GUID_LiuguangProfile,
            kDisplayName,
            static_cast<ULONG>(wcslen(kDisplayName)),
            module_path,
            static_cast<ULONG>(wcslen(module_path)),
            0
        );
        profiles->EnableLanguageProfile(CLSID_LiuguangTextService, kZhCnLangId, GUID_LiuguangProfile, TRUE);
        profiles->Release();
    }

    ITfCategoryMgr* cat_mgr = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_TF_CategoryMgr, nullptr, CLSCTX_INPROC_SERVER, IID_ITfCategoryMgr, reinterpret_cast<void**>(&cat_mgr))) && cat_mgr) {
        cat_mgr->RegisterCategory(CLSID_LiuguangTextService, GUID_TFCAT_TIP_KEYBOARD, CLSID_LiuguangTextService);
        cat_mgr->RegisterCategory(CLSID_LiuguangTextService, kCatImmersiveSupport, CLSID_LiuguangTextService);
        cat_mgr->RegisterCategory(CLSID_LiuguangTextService, kCatSystraySupport, CLSID_LiuguangTextService);
        cat_mgr->RegisterCategory(CLSID_LiuguangTextService, kCatUiElementEnabled, CLSID_LiuguangTextService);
        cat_mgr->Release();
    }

    return S_OK;
}

STDAPI DllUnregisterServer() {
    ITfCategoryMgr* cat_mgr = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_TF_CategoryMgr, nullptr, CLSCTX_INPROC_SERVER, IID_ITfCategoryMgr, reinterpret_cast<void**>(&cat_mgr))) && cat_mgr) {
        cat_mgr->UnregisterCategory(CLSID_LiuguangTextService, GUID_TFCAT_TIP_KEYBOARD, CLSID_LiuguangTextService);
        cat_mgr->UnregisterCategory(CLSID_LiuguangTextService, kCatImmersiveSupport, CLSID_LiuguangTextService);
        cat_mgr->UnregisterCategory(CLSID_LiuguangTextService, kCatSystraySupport, CLSID_LiuguangTextService);
        cat_mgr->UnregisterCategory(CLSID_LiuguangTextService, kCatUiElementEnabled, CLSID_LiuguangTextService);
        cat_mgr->Release();
    }

    ITfInputProcessorProfiles* profiles = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_TF_InputProcessorProfiles, nullptr, CLSCTX_INPROC_SERVER, IID_ITfInputProcessorProfiles, reinterpret_cast<void**>(&profiles))) && profiles) {
        profiles->Unregister(CLSID_LiuguangTextService);
        profiles->Release();
    }

    wchar_t clsid_str[64]{};
    StringFromGUID2(CLSID_LiuguangTextService, clsid_str, 64);
    std::wstring inproc_path = std::wstring(L"CLSID\\") + clsid_str + L"\\InProcServer32";
    std::wstring key_path = std::wstring(L"CLSID\\") + clsid_str;
    RegDeleteKeyW(HKEY_CLASSES_ROOT, inproc_path.c_str());
    RegDeleteKeyW(HKEY_CLASSES_ROOT, key_path.c_str());

    return S_OK;
}
