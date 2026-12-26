// dlssnr_page.h -- DirectShow IPropertyPage hosting the V3 settings panel.
#pragma once
#include <ocidl.h>

class CDlssNrPage : public IPropertyPage {
public:
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IPropertyPage) { *ppv = static_cast<IPropertyPage*>(this); AddRef(); return S_OK; }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef()  { return InterlockedIncrement(&m_ref); }
    STDMETHODIMP_(ULONG) Release() { LONG r = InterlockedDecrement(&m_ref); if (r == 0) delete this; return r; }

    STDMETHODIMP SetPageSite(IPropertyPageSite* s) { if (m_site) m_site->Release(); m_site = s; if (m_site) m_site->AddRef(); return S_OK; }
    STDMETHODIMP Activate(HWND frame, LPCRECT prc, BOOL) {
        m_hwnd = DlssNrCreateSettings(frame, false);
        if (!m_hwnd) return E_FAIL;
        if (auto* ui = (DlssNrSettings*)GetWindowLongPtrW(m_hwnd, GWLP_USERDATA)) {
            ui->onChanged = &OnUiChangedThunk; ui->onChangedCtx = this;
        }
        if (prc) Move(prc);
        Show(SW_SHOW);
        return S_OK;
    }
    STDMETHODIMP Deactivate() { if (m_hwnd) { DestroyWindow(m_hwnd); m_hwnd = nullptr; } return S_OK; }
    STDMETHODIMP GetPageInfo(PROPPAGEINFO* info) {
        if (!info) return E_POINTER;
        ZeroMemory(info, sizeof(*info));
        info->cb = sizeof(*info); info->size = { DlssNrWantWidth(false), DlssNrWantHeight(false) };
        const wchar_t* t = L"DLSSNR"; size_t cb = (wcslen(t) + 1) * sizeof(wchar_t);
        info->pszTitle = (LPOLESTR)CoTaskMemAlloc(cb);
        if (!info->pszTitle) return E_OUTOFMEMORY;
        memcpy(info->pszTitle, t, cb); return S_OK;
    }
    STDMETHODIMP SetObjects(ULONG, IUnknown**) { return S_OK; }
    STDMETHODIMP Show(UINT cmd) { if (m_hwnd) ShowWindow(m_hwnd, cmd); return S_OK; }
    STDMETHODIMP Move(LPCRECT r) {
        if (m_hwnd && r) SetWindowPos(m_hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        return S_OK;
    }
    STDMETHODIMP IsPageDirty() { return m_dirty ? S_OK : S_FALSE; }
    STDMETHODIMP Apply() {
        DlssNrPush(m_hwnd, true); m_dirty = false;
        if (m_site) m_site->OnStatusChange(PROPPAGESTATUS_CLEAN);
        return S_OK;
    }
    STDMETHODIMP Help(LPCOLESTR) { return E_NOTIMPL; }
    STDMETHODIMP TranslateAccelerator(MSG*) { return E_NOTIMPL; }
private:
    static void OnUiChangedThunk(void* c) { auto* s = (CDlssNrPage*)c; s->m_dirty = true; if (s->m_site) s->m_site->OnStatusChange(PROPPAGESTATUS_DIRTY); }
    LONG m_ref = 1; IPropertyPageSite* m_site = nullptr; HWND m_hwnd = nullptr; bool m_dirty = false;
};
