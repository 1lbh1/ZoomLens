// 两个小工具（自动修复 / 安装程序）共用的极简深色界面
#pragma once
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
using namespace Gdiplus;

static float UiS(float v, int dpi) { return v * (float)dpi / 96.0f; }

static void UiRoundPath(GraphicsPath& p, REAL x, REAL y, REAL w, REAL h, REAL r)
{
    REAL d = r * 2.0f;
    p.AddArc(x, y, d, d, 180.0f, 90.0f);
    p.AddArc(x + w - d, y, d, d, 270.0f, 90.0f);
    p.AddArc(x + w - d, y + h - d, d, d, 0.0f, 90.0f);
    p.AddArc(x, y + h - d, d, d, 90.0f, 90.0f);
    p.CloseFigure();
}

// 双缓冲绘制：所有内容先画到内存 DC，最后一次性 BitBlt，避免闪烁
struct UiCanvas {
    HWND hwnd = nullptr;
    HDC  wndDc = nullptr;
    HDC  memDc = nullptr;
    HBITMAP bmp = nullptr;
    HGDIOBJ oldBmp = nullptr;
    PAINTSTRUCT ps = {};
    int w = 1, h = 1;
    Graphics* g = nullptr;
};

static void UiPaintStart(UiCanvas& c, HWND hwnd)
{
    c.hwnd = hwnd;
    c.wndDc = BeginPaint(hwnd, &c.ps);
    RECT rc; GetClientRect(hwnd, &rc);
    if (rc.right > 0) c.w = rc.right;
    if (rc.bottom > 0) c.h = rc.bottom;

    c.memDc = CreateCompatibleDC(c.wndDc);
    c.bmp = CreateCompatibleBitmap(c.wndDc, c.w, c.h);
    c.oldBmp = SelectObject(c.memDc, c.bmp);

    c.g = new Graphics(c.memDc);
    c.g->SetSmoothingMode(SmoothingModeAntiAlias);
    c.g->SetPixelOffsetMode(PixelOffsetModeHalf);
    c.g->SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
}

static void UiPaintEnd(UiCanvas& c)
{
    if (c.g) { delete c.g; c.g = nullptr; }
    BitBlt(c.wndDc, 0, 0, c.w, c.h, c.memDc, 0, 0, SRCCOPY);
    if (c.oldBmp) SelectObject(c.memDc, c.oldBmp);
    if (c.bmp) DeleteObject(c.bmp);
    if (c.memDc) DeleteDC(c.memDc);
    EndPaint(c.hwnd, &c.ps);
}

// 把窗口切成圆角（和卡片同一半径），配合双缓冲彻底消除角上的残影
static void UiRoundWindow(HWND hwnd, int dpi, float radius)
{
    RECT rc; GetClientRect(hwnd, &rc);
    if (rc.right <= 0 || rc.bottom <= 0) return;
    int d = (int)(UiS(radius, dpi) * 2.0f);
    HRGN rgn = CreateRoundRectRgn(0, 0, rc.right + 1, rc.bottom + 1, d, d);
    if (rgn) SetWindowRgn(hwnd, rgn, TRUE);
}

// 深色圆角卡片
static void UiCard(Graphics& g, REAL w, REAL h, REAL radius)
{
    GraphicsPath p;
    UiRoundPath(p, 0.5f, 0.5f, w - 1.0f, h - 1.0f, radius);
    SolidBrush bg(Color(255, 17, 19, 25));
    g.FillRectangle(&bg, 0.0f, 0.0f, w, h);   // 先铺满，圆角外不留垃圾像素
    g.FillPath(&bg, &p);
    Pen edge(Color(255, 42, 46, 58), 1.0f);
    g.DrawPath(&edge, &p);
    LinearGradientBrush accent(PointF(0, 0), PointF(w, 0),
                               Color(140, 79, 209, 255), Color(0, 79, 209, 255));
    Pen top(&accent, 1.6f);
    g.DrawLine(&top, radius * 0.8f, 0.8f, w - radius * 0.8f, 0.8f);
}

static void UiText(Graphics& g, const wchar_t* s, Font* f, Color c,
                   REAL x, REAL y, REAL w, REAL h,
                   StringAlignment al = StringAlignmentNear, bool wrap = false)
{
    StringFormat sf;
    sf.SetAlignment(al);
    sf.SetLineAlignment(StringAlignmentCenter);
    sf.SetTrimming(StringTrimmingEllipsisCharacter);
    if (wrap) { sf.SetFormatFlags(StringFormatFlagsLineLimit); }
    SolidBrush b(c);
    g.DrawString(s, -1, f, RectF(x, y, w, h), &sf, &b);
}

// primary=亮蓝填充按钮，其它=描边按钮
static void UiButton(Graphics& g, RECT r, const wchar_t* s, Font* f, bool primary, bool hover, int dpi)
{
    REAL x = (REAL)r.left, y = (REAL)r.top;
    REAL w = (REAL)(r.right - r.left), h = (REAL)(r.bottom - r.top);
    REAL rad = UiS(8.0f, dpi);
    GraphicsPath p;
    UiRoundPath(p, x, y, w, h, rad);
    if (primary) {
        LinearGradientBrush b(PointF(x, y), PointF(x + w, y + h),
                              hover ? Color(255, 118, 224, 255) : Color(255, 79, 209, 255),
                              hover ? Color(255, 79, 190, 255) : Color(255, 52, 178, 240));
        g.FillPath(&b, &p);
        UiText(g, s, f, Color(255, 8, 12, 18), x, y, w, h, StringAlignmentCenter);
    } else {
        SolidBrush b(hover ? Color(255, 34, 38, 48) : Color(255, 26, 29, 38));
        g.FillPath(&b, &p);
        Pen e(Color(255, 56, 62, 78), 1.0f);
        g.DrawPath(&e, &p);
        UiText(g, s, f, Color(255, 214, 222, 234), x, y, w, h, StringAlignmentCenter);
    }
}
