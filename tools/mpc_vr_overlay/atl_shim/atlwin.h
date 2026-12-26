#pragma once
#include <windows.h>

class CWindow {
public:
    HWND m_hWnd = nullptr;
    CWindow(HWND hWnd = nullptr) noexcept : m_hWnd(hWnd) {}
    CWindow& operator=(HWND hWnd) noexcept { m_hWnd = hWnd; return *this; }
    operator HWND() const noexcept { return m_hWnd; }
    BOOL IsWindow() const noexcept { return ::IsWindow(m_hWnd); }

    CWindow GetDlgItem(int nID) const noexcept { return CWindow(::GetDlgItem(m_hWnd, nID)); }
    BOOL SetDlgItemTextW(int nID, LPCWSTR lpszString) noexcept { return ::SetDlgItemTextW(m_hWnd, nID, lpszString); }
    BOOL SetDlgItemInt(int nID, UINT nValue, BOOL bSigned = TRUE) noexcept { return ::SetDlgItemInt(m_hWnd, nID, nValue, bSigned); }
    UINT GetDlgItemInt(int nID, BOOL* lpTrans = nullptr, BOOL bSigned = TRUE) const noexcept { return ::GetDlgItemInt(m_hWnd, nID, lpTrans, bSigned); }
    LRESULT SendDlgItemMessageW(int nID, UINT message, WPARAM wParam = 0, LPARAM lParam = 0) noexcept { return ::SendDlgItemMessageW(m_hWnd, nID, message, wParam, lParam); }
    LRESULT SendMessageW(UINT message, WPARAM wParam = 0, LPARAM lParam = 0) noexcept { return ::SendMessageW(m_hWnd, message, wParam, lParam); }
    static LRESULT SendMessageW(HWND h, UINT message, WPARAM wParam = 0, LPARAM lParam = 0) noexcept { return ::SendMessageW(h, message, wParam, lParam); }
    BOOL PostMessageW(UINT message, WPARAM wParam = 0, LPARAM lParam = 0) noexcept { return ::PostMessageW(m_hWnd, message, wParam, lParam); }
    BOOL CheckDlgButton(int nIDButton, UINT nCheck) noexcept { return ::CheckDlgButton(m_hWnd, nIDButton, nCheck); }
    UINT IsDlgButtonChecked(int nIDButton) const noexcept { return ::IsDlgButtonChecked(m_hWnd, nIDButton); }
    BOOL EnableWindow(BOOL bEnable = TRUE) noexcept { return ::EnableWindow(m_hWnd, bEnable); }
    BOOL ShowWindow(int nCmdShow) noexcept { return ::ShowWindow(m_hWnd, nCmdShow); }
    BOOL SetWindowTextW(LPCWSTR lpszString) noexcept { return ::SetWindowTextW(m_hWnd, lpszString); }
    void SetFont(HFONT hFont, BOOL bRedraw = TRUE) noexcept { ::SendMessageW(m_hWnd, WM_SETFONT, (WPARAM)hFont, MAKELPARAM(bRedraw, 0)); }
    BOOL GetClientRect(LPRECT lpRect) const noexcept { return ::GetClientRect(m_hWnd, lpRect); }
    BOOL GetWindowRect(LPRECT lpRect) const noexcept { return ::GetWindowRect(m_hWnd, lpRect); }
    BOOL ScreenToClient(LPPOINT lpPoint) const noexcept { return ::ScreenToClient(m_hWnd, lpPoint); }
    BOOL MoveWindow(int x, int y, int w, int h, BOOL bRepaint = TRUE) noexcept { return ::MoveWindow(m_hWnd, x, y, w, h, bRepaint); }
    BOOL Invalidate(BOOL bErase = TRUE) noexcept { return ::InvalidateRect(m_hWnd, nullptr, bErase); }
    BOOL UpdateWindow() noexcept { return ::UpdateWindow(m_hWnd); }
    HDC  GetWindowDC() noexcept { return ::GetWindowDC(m_hWnd); }
    int  ReleaseDC(HDC hDC) noexcept { return ::ReleaseDC(m_hWnd, hDC); }
    int  MessageBoxW(LPCWSTR lpszText, LPCWSTR lpszCaption = nullptr, UINT nType = MB_OK) noexcept { return ::MessageBoxW(m_hWnd, lpszText, lpszCaption, nType); }
    BOOL SetWindowPos(HWND hWndInsertAfter, int x, int y, int cx, int cy, UINT nFlags) noexcept { return ::SetWindowPos(m_hWnd, hWndInsertAfter, x, y, cx, cy, nFlags); }
};
