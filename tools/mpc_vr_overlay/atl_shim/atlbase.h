#pragma once
#include <windows.h>
#include <commctrl.h>
#include <dxgiformat.h>
#include <unknwn.h>
#include <objbase.h>
#include <stddef.h>

extern "C" IMAGE_DOS_HEADER __ImageBase;

template <class T>
class CComPtr {
public:
    T* p = nullptr;
    CComPtr() noexcept = default;
    CComPtr(T* lp) noexcept : p(lp) { if (p) p->AddRef(); }
    CComPtr(const CComPtr<T>& lp) noexcept : p(lp.p) { if (p) p->AddRef(); }
    CComPtr(CComPtr<T>&& lp) noexcept : p(lp.p) { lp.p = nullptr; }
    ~CComPtr() noexcept { if (p) p->Release(); }

    void Release() noexcept { T* t = p; if (t) { p = nullptr; t->Release(); } }
    void Attach(T* p2) noexcept { if (p) p->Release(); p = p2; }
    T* Detach() noexcept { T* pt = p; p = nullptr; return pt; }

    operator T*() const noexcept { return p; }
    T& operator*() const { return *p; }
    T** operator&() noexcept { return &p; }
    T* operator->() const noexcept { return p; }
    bool operator!() const noexcept { return p == nullptr; }
    bool operator==(T* pT) const noexcept { return p == pT; }
    bool operator!=(T* pT) const noexcept { return p != pT; }

    T* operator=(T* lp) noexcept {
        if (p != lp) { if (lp) lp->AddRef(); if (p) p->Release(); p = lp; }
        return p;
    }
    T* operator=(const CComPtr<T>& lp) noexcept { return (*this = lp.p); }
    T* operator=(CComPtr<T>&& lp) noexcept {
        if (this != &lp) { if (p) p->Release(); p = lp.p; lp.p = nullptr; }
        return p;
    }
    template <class Q>
    HRESULT QueryInterface(Q** pp) const noexcept {
        return p ? p->QueryInterface(__uuidof(Q), (void**)pp) : E_POINTER;
    }
    HRESULT CopyTo(T** ppT) const noexcept {
        if (!ppT) return E_POINTER;
        *ppT = p;
        if (p) p->AddRef();
        return S_OK;
    }
    HRESULT CoCreateInstance(REFCLSID rclsid, LPUNKNOWN pUnkOuter = nullptr, DWORD dwClsContext = CLSCTX_ALL) noexcept {
        return ::CoCreateInstance(rclsid, pUnkOuter, dwClsContext, __uuidof(T), (void**)&p);
    }
};

template <class T, const IID* piid = &__uuidof(T)>
class CComQIPtr : public CComPtr<T> {
public:
    using CComPtr<T>::p;
    CComQIPtr() noexcept = default;
    CComQIPtr(T* lp) noexcept : CComPtr<T>(lp) {}
    CComQIPtr(const CComQIPtr<T, piid>& lp) noexcept : CComPtr<T>(lp.p) {}
    CComQIPtr(IUnknown* lp) noexcept {
        if (lp) lp->QueryInterface(*piid, (void**)&p);
    }
    T* operator=(T* lp) noexcept { return CComPtr<T>::operator=(lp); }
    T* operator=(const CComQIPtr<T, piid>& lp) noexcept { return CComPtr<T>::operator=(lp.p); }
    T* operator=(IUnknown* lp) noexcept {
        T* q = nullptr;
        if (lp) lp->QueryInterface(*piid, (void**)&q);
        if (p) p->Release();
        p = q;
        return p;
    }
};

class CRegKey {
public:
    HKEY m_hKey = nullptr;
    CRegKey() noexcept = default;
    ~CRegKey() noexcept { Close(); }
    LONG Close() noexcept {
        LONG r = ERROR_SUCCESS;
        if (m_hKey) { r = RegCloseKey(m_hKey); m_hKey = nullptr; }
        return r;
    }
    LONG Open(HKEY hKeyParent, LPCWSTR lpszKeyName, REGSAM samDesired = KEY_READ | KEY_WRITE) noexcept {
        Close();
        return RegOpenKeyExW(hKeyParent, lpszKeyName, 0, samDesired, &m_hKey);
    }
    LONG Create(HKEY hKeyParent, LPCWSTR lpszKeyName, LPWSTR lpszClass = REG_NONE,
                DWORD dwOptions = REG_OPTION_NON_VOLATILE, REGSAM samDesired = KEY_READ | KEY_WRITE,
                LPSECURITY_ATTRIBUTES lpSecAttr = nullptr, LPDWORD lpdwDisposition = nullptr) noexcept {
        Close();
        return RegCreateKeyExW(hKeyParent, lpszKeyName, 0, lpszClass, dwOptions, samDesired, lpSecAttr, &m_hKey, lpdwDisposition);
    }
    LONG QueryDWORDValue(LPCWSTR pszValueName, DWORD& dwValue) noexcept {
        DWORD type = 0, cb = sizeof(DWORD);
        LONG r = RegQueryValueExW(m_hKey, pszValueName, nullptr, &type, (LPBYTE)&dwValue, &cb);
        if (r != ERROR_SUCCESS) return r;
        return (type == REG_DWORD) ? ERROR_SUCCESS : ERROR_INVALID_DATA;
    }
    LONG SetDWORDValue(LPCWSTR pszValueName, DWORD dwValue) noexcept {
        return RegSetValueExW(m_hKey, pszValueName, 0, REG_DWORD, (const BYTE*)&dwValue, sizeof(DWORD));
    }
    LONG QueryStringValue(LPCWSTR pszValueName, LPWSTR pszValue, ULONG* pnChars) noexcept {
        if (!pnChars) return ERROR_INVALID_PARAMETER;
        DWORD type = 0, cb = (*pnChars) * sizeof(WCHAR);
        LONG r = RegQueryValueExW(m_hKey, pszValueName, nullptr, &type, (LPBYTE)pszValue, &cb);
        *pnChars = cb / sizeof(WCHAR);
        if (r != ERROR_SUCCESS) return r;
        return (type == REG_SZ || type == REG_EXPAND_SZ) ? ERROR_SUCCESS : ERROR_INVALID_DATA;
    }
    LONG SetStringValue(LPCWSTR pszValueName, LPCWSTR pszValue, DWORD dwType = REG_SZ) noexcept {
        if (!pszValue) return ERROR_INVALID_PARAMETER;
        return RegSetValueExW(m_hKey, pszValueName, 0, dwType, (const BYTE*)pszValue, (DWORD)((wcslen(pszValue) + 1) * sizeof(WCHAR)));
    }
    LONG DeleteValue(LPCWSTR lpszValue) noexcept { return RegDeleteValueW(m_hKey, lpszValue); }
    operator HKEY() const noexcept { return m_hKey; }
};
