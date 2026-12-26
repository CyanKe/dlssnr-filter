#pragma once
#include <windows.h>

class CSize;
class CPoint;
class CRect;

class CSize : public tagSIZE {
public:
    CSize() noexcept { cx = 0; cy = 0; }
    CSize(int initCX, int initCY) noexcept { cx = initCX; cy = initCY; }
    CSize(SIZE initSize) noexcept { *(SIZE*)this = initSize; }
    CSize(POINT initPt) noexcept { cx = initPt.x; cy = initPt.y; }
    void SetSize(int CX, int CY) noexcept { cx = CX; cy = CY; }
    BOOL operator==(SIZE size) const noexcept { return cx == size.cx && cy == size.cy; }
    BOOL operator!=(SIZE size) const noexcept { return cx != size.cx || cy != size.cy; }
    CSize operator+(SIZE size) const noexcept { return CSize(cx + size.cx, cy + size.cy); }
    CSize operator-(SIZE size) const noexcept { return CSize(cx - size.cx, cy - size.cy); }
    CSize operator-() const noexcept { return CSize(-cx, -cy); }
};

class CPoint : public tagPOINT {
public:
    CPoint() noexcept { x = 0; y = 0; }
    CPoint(int initX, int initY) noexcept { x = initX; y = initY; }
    CPoint(POINT initPt) noexcept { *(POINT*)this = initPt; }
    CPoint(SIZE initSize) noexcept { x = initSize.cx; y = initSize.cy; }
    void Offset(int xOffset, int yOffset) noexcept { x += xOffset; y += yOffset; }
    void Offset(POINT pt) noexcept { x += pt.x; y += pt.y; }
    void Offset(SIZE sz) noexcept { x += sz.cx; y += sz.cy; }
    void SetPoint(int X, int Y) noexcept { x = X; y = Y; }
    BOOL operator==(POINT pt) const noexcept { return x == pt.x && y == pt.y; }
    BOOL operator!=(POINT pt) const noexcept { return x != pt.x || y != pt.y; }
    void operator+=(SIZE sz) noexcept { x += sz.cx; y += sz.cy; }
    void operator-=(SIZE sz) noexcept { x -= sz.cx; y -= sz.cy; }
    void operator+=(POINT pt) noexcept { x += pt.x; y += pt.y; }
    void operator-=(POINT pt) noexcept { x -= pt.x; y -= pt.y; }
    CPoint operator+(SIZE sz) const noexcept { return CPoint(x + sz.cx, y + sz.cy); }
    CPoint operator-(SIZE sz) const noexcept { return CPoint(x - sz.cx, y - sz.cy); }
    CPoint operator+(POINT pt) const noexcept { return CPoint(x + pt.x, y + pt.y); }
    CSize  operator-(POINT pt) const noexcept { return CSize(x - pt.x, y - pt.y); }
    CPoint operator-() const noexcept { return CPoint(-x, -y); }
};

class CRect : public tagRECT {
public:
    CRect() noexcept { left = top = right = bottom = 0; }
    CRect(int l, int t, int r, int b) noexcept { left = l; top = t; right = r; bottom = b; }
    CRect(const RECT& srcRect) noexcept { CopyRect(this, &srcRect); }
    CRect(LPCRECT lpSrcRect) noexcept { CopyRect(this, lpSrcRect); }
    CRect(POINT point, SIZE size) noexcept { right = (left = point.x) + size.cx; bottom = (top = point.y) + size.cy; }
    CRect(POINT topLeft, POINT bottomRight) noexcept { left = topLeft.x; top = topLeft.y; right = bottomRight.x; bottom = bottomRight.y; }

    int Width() const noexcept { return right - left; }
    int Height() const noexcept { return bottom - top; }
    CSize Size() const noexcept { return CSize(right - left, bottom - top); }
    CPoint& TopLeft() noexcept { return *((CPoint*)this); }
    CPoint& BottomRight() noexcept { return *((CPoint*)this + 1); }
    const CPoint& TopLeft() const noexcept { return *((const CPoint*)this); }
    const CPoint& BottomRight() const noexcept { return *((const CPoint*)this + 1); }
    CPoint CenterPoint() const noexcept { return CPoint((left + right) / 2, (top + bottom) / 2); }
    operator LPRECT() noexcept { return this; }
    operator LPCRECT() const noexcept { return this; }

    BOOL IsRectEmpty() const noexcept { return ::IsRectEmpty(this); }
    BOOL IsRectNull() const noexcept { return (left == 0 && right == 0 && top == 0 && bottom == 0); }
    BOOL PtInRect(POINT pt) const noexcept { return ::PtInRect(this, pt); }
    void SetRect(int x1, int y1, int x2, int y2) noexcept { ::SetRect(this, x1, y1, x2, y2); }
    void SetRectEmpty() noexcept { ::SetRectEmpty(this); }
    void CopyRect(LPCRECT lpSrcRect) noexcept { ::CopyRect(this, lpSrcRect); }
    static void CopyRect(LPRECT dst, LPCRECT src) noexcept { ::CopyRect(dst, src); }
    BOOL EqualRect(LPCRECT lpRect) const noexcept { return ::EqualRect(this, lpRect); }
    void InflateRect(int x, int y) noexcept { ::InflateRect(this, x, y); }
    void InflateRect(SIZE sz) noexcept { ::InflateRect(this, sz.cx, sz.cy); }
    void InflateRect(int l, int t, int r, int b) noexcept { left -= l; top -= t; right += r; bottom += b; }
    void DeflateRect(int x, int y) noexcept { ::InflateRect(this, -x, -y); }
    void DeflateRect(int l, int t, int r, int b) noexcept { left += l; top += t; right -= r; bottom -= b; }
    void OffsetRect(int x, int y) noexcept { ::OffsetRect(this, x, y); }
    void OffsetRect(SIZE sz) noexcept { ::OffsetRect(this, sz.cx, sz.cy); }
    void OffsetRect(POINT pt) noexcept { ::OffsetRect(this, pt.x, pt.y); }
    void MoveToX(int x) noexcept { right = Width() + x; left = x; }
    void MoveToY(int y) noexcept { bottom = Height() + y; top = y; }
    void MoveToXY(int x, int y) noexcept { MoveToX(x); MoveToY(y); }
    void NormalizeRect() noexcept {
        int nTemp;
        if (left > right) { nTemp = left; left = right; right = nTemp; }
        if (top > bottom) { nTemp = top; top = bottom; bottom = nTemp; }
    }
    BOOL IntersectRect(LPCRECT lpRect1, LPCRECT lpRect2) noexcept { return ::IntersectRect(this, lpRect1, lpRect2); }
    BOOL UnionRect(LPCRECT lpRect1, LPCRECT lpRect2) noexcept { return ::UnionRect(this, lpRect1, lpRect2); }
    BOOL SubtractRect(LPCRECT lpRectSrc1, LPCRECT lpRectSrc2) noexcept { return ::SubtractRect(this, lpRectSrc1, lpRectSrc2); }

    void operator=(const RECT& srcRect) noexcept { ::CopyRect(this, &srcRect); }
    BOOL operator==(const RECT& rect) const noexcept { return ::EqualRect(this, &rect); }
    BOOL operator!=(const RECT& rect) const noexcept { return !::EqualRect(this, &rect); }
    void operator+=(POINT pt) noexcept { ::OffsetRect(this, pt.x, pt.y); }
    void operator-=(POINT pt) noexcept { ::OffsetRect(this, -pt.x, -pt.y); }
    void operator+=(SIZE sz) noexcept { ::OffsetRect(this, sz.cx, sz.cy); }
    void operator-=(SIZE sz) noexcept { ::OffsetRect(this, -sz.cx, -sz.cy); }
    CRect operator+(POINT pt) const noexcept { CRect r(*this); ::OffsetRect(&r, pt.x, pt.y); return r; }
    CRect operator-(POINT pt) const noexcept { CRect r(*this); ::OffsetRect(&r, -pt.x, -pt.y); return r; }
    CRect operator+(SIZE sz) const noexcept { CRect r(*this); ::OffsetRect(&r, sz.cx, sz.cy); return r; }
    CRect operator-(SIZE sz) const noexcept { CRect r(*this); ::OffsetRect(&r, -sz.cx, -sz.cy); return r; }
    CRect operator&(const RECT& r2) const noexcept { CRect r; ::IntersectRect(&r, this, &r2); return r; }
    CRect operator|(const RECT& r2) const noexcept { CRect r; ::UnionRect(&r, this, &r2); return r; }
    void operator&=(const RECT& r2) noexcept { ::IntersectRect(this, this, &r2); }
    void operator|=(const RECT& r2) noexcept { ::UnionRect(this, this, &r2); }
};
