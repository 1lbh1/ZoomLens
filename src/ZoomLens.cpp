// 文字放大镜 v2 —— 极简圆圈版
// Win32 + GDI+ + Windows Magnification API（文字清晰，占用极小）
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX

#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <magnification.h>
#include <gdiplus.h>
#include <urlmon.h>
#include <cmath>
#include <cwchar>
#include <cstdio>
#include <string>

using namespace Gdiplus;

#define APP_TITLE     L"文字放大镜"
#define APP_VERSION   L"0.9.0"
#define VER_JSON_URL  L"https://raw.githubusercontent.com/1lbh1/ZoomLens/main/version.json"
#define VER_EXE_URL   L"https://github.com/1lbh1/ZoomLens/releases/latest/download/ZoomLens.exe"
#define WM_TRAYMSG    (WM_APP + 1)
#define TIMER_SRC     1

#define HOT_SHOW      1
#define HOT_FOLLOW    2   // 预留
#define HOT_IN        3
#define HOT_OUT       4
#define HOT_QUIT      5

// ------------------------------------------------------------------ 状态

static HWND      g_hwnd   = nullptr;   // 圆圈宿主窗口
static HWND      g_hMag   = nullptr;   // 系统放大镜控件
static HWND      g_hChip  = nullptr;   // 关闭按钮
static HWND      g_hSet   = nullptr;   // 设置面板
static HINSTANCE g_hinst  = nullptr;
static WNDPROC   g_oldMagProc = nullptr;

static double    g_scale  = 3.0;
static const double kMinScale = 1.5, kMaxScale = 6.0;
static int       g_diam   = 240;        // 逻辑直径
static bool      g_visible = true;
static bool      g_hoverChip = false;
static bool      g_dragging = false;
static POINT     g_dragMouse;
static RECT      g_dragRect;
static UINT      g_dpi = 96;
static ULONG_PTR g_gdip = 0;
static NOTIFYICONDATAW g_nid;
static bool      g_tray = false;
static bool      g_magOk = false;

// 放大镜 DLL
static BOOL (WINAPI *pMagInit)() = nullptr;
static BOOL (WINAPI *pMagUninit)() = nullptr;
static BOOL (WINAPI *pMagSetSource)(HWND, const RECT*) = nullptr;
static BOOL (WINAPI *pMagSetXform)(HWND, const MAGTRANSFORM*) = nullptr;
static BOOL (WINAPI *pMagSetFilter)(HWND, DWORD, int, const HWND*) = nullptr;

// 设置面板控件区
static RECT rSetClose, rZoom, rSize, rAuto, rDone;

// GDI 回退缓冲
static HDC     g_memDC = nullptr;
static HBITMAP g_memBmp = nullptr;
static HGDIOBJ g_oldBmp = nullptr;
static int     g_memW = 0, g_memH = 0;

static Font* fTitle = nullptr;
static Font* fBody  = nullptr;
static Font* fSmall = nullptr;
static Font* fZoomBig = nullptr;

static int  Px(int v) { return MulDiv(v, (int)g_dpi, 96); }
static REAL SF(REAL v) { return v * (REAL)g_dpi / 96.0f; }
static int  DiamPx() { return Px(g_diam); }
static int  RingPx() { int r = Px(6); return r < 3 ? 3 : r; }
static int  ChipPx() { return Px(26); }

// 前置声明
static void ShowLens(bool show);
static void OpenSettings();
static void LayoutChip();
static void ApplyGeometry();
static void UpdateSource();
static void SetZoom(double v);
static void CheckUpdate(bool force);


// ------------------------------------------------------------------ DPI

static void SetDpiAware()
{
    HMODULE u = GetModuleHandleW(L"user32.dll");
    typedef BOOL (WINAPI *PFN_SPDAC)(HANDLE);
    PFN_SPDAC p1 = (PFN_SPDAC)GetProcAddress(u, "SetProcessDpiAwarenessContext");
    if (p1 && p1((HANDLE)(LONG_PTR)-4)) return;
    typedef BOOL (WINAPI *PFN_SPDA)();
    PFN_SPDA p2 = (PFN_SPDA)GetProcAddress(u, "SetProcessDPIAware");
    if (p2) p2();
}

static UINT SystemDpi()
{
    HMODULE u = GetModuleHandleW(L"user32.dll");
    typedef UINT (WINAPI *PFN_GDFS)();
    PFN_GDFS p = (PFN_GDFS)GetProcAddress(u, "GetDpiForSystem");
    if (p) { UINT d = p(); if (d >= 96) return d; }
    HDC dc = GetDC(nullptr);
    UINT d = (UINT)GetDeviceCaps(dc, LOGPIXELSX);
    ReleaseDC(nullptr, dc);
    return d ? d : 96;
}

static void CreateFonts()
{
    delete fTitle; delete fBody; delete fSmall; delete fZoomBig;
    fTitle  = new Font(L"Microsoft YaHei UI", SF(15.0f), FontStyleBold, UnitPixel);
    fBody   = new Font(L"Microsoft YaHei UI", SF(13.0f), FontStyleRegular, UnitPixel);
    fSmall  = new Font(L"Microsoft YaHei UI", SF(11.5f), FontStyleRegular, UnitPixel);
    fZoomBig = new Font(L"Segoe UI", SF(18.0f), FontStyleBold, UnitPixel);
}

// ------------------------------------------------------------------ 配置

static void IniPath(wchar_t* out, size_t cch)
{
    GetModuleFileNameW(nullptr, out, (DWORD)cch);
    wchar_t* p = wcsrchr(out, L'\\');
    if (p) *(p + 1) = 0;
    wcsncat(out, L"ZoomLens.ini", cch - wcslen(out) - 1);
}

static void LoadCfg()
{
    wchar_t ini[MAX_PATH];
    IniPath(ini, MAX_PATH);
    int sc = GetPrivateProfileIntW(L"cfg", L"scale10", 30, ini);
    g_scale = sc / 10.0;
    if (g_scale < kMinScale || g_scale > kMaxScale) g_scale = 3.0;
    g_diam = GetPrivateProfileIntW(L"cfg", L"diam", 240, ini);
    if (g_diam < 160 || g_diam > 460) g_diam = 240;
    // 圆圈固定位置，不再跟随鼠标
    int x = GetPrivateProfileIntW(L"win", L"x", -100000, ini);
    int y = GetPrivateProfileIntW(L"win", L"y", -100000, ini);
    if (x != -100000 && y != -100000) {
        int d = DiamPx();
        SetWindowPos(g_hwnd, nullptr, x, y, d, d, SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

static void SaveCfg()
{
    wchar_t ini[MAX_PATH];
    IniPath(ini, MAX_PATH);
    wchar_t b[64];
    RECT rc; GetWindowRect(g_hwnd, &rc);
    swprintf(b, 64, L"%d", (int)(g_scale * 10 + 0.5)); WritePrivateProfileStringW(L"cfg", L"scale10", b, ini);
    swprintf(b, 64, L"%d", g_diam);                    WritePrivateProfileStringW(L"cfg", L"diam", b, ini);

    swprintf(b, 64, L"%d", (int)rc.left);              WritePrivateProfileStringW(L"win", L"x", b, ini);
    swprintf(b, 64, L"%d", (int)rc.top);               WritePrivateProfileStringW(L"win", L"y", b, ini);
}

static bool AutoStartOn()
{
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_READ, &k) != ERROR_SUCCESS)
        return false;
    wchar_t buf[MAX_PATH * 2];
    DWORD cb = sizeof(buf), type = 0;
    bool on = RegQueryValueExW(k, APP_TITLE, nullptr, &type, (BYTE*)buf, &cb) == ERROR_SUCCESS;
    RegCloseKey(k);
    return on;
}

static void SetAutoStart(bool on)
{
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_SET_VALUE, &k) != ERROR_SUCCESS)
        return;
    if (on) {
        wchar_t path[MAX_PATH];
        GetModuleFileNameW(nullptr, path, MAX_PATH);
        wchar_t val[MAX_PATH + 8];
        swprintf(val, MAX_PATH + 8, L"\"%s\"", path);
        RegSetValueExW(k, APP_TITLE, 0, REG_SZ, (const BYTE*)val,
                       (DWORD)((wcslen(val) + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteValueW(k, APP_TITLE);
    }
    RegCloseKey(k);
}

// ------------------------------------------------------------------ 绘图工具

static void AddRound(GraphicsPath& p, const RectF& r, REAL rad)
{
    REAL d = rad * 2.0f;
    if (d > r.Width)  d = r.Width;
    if (d > r.Height) d = r.Height;
    p.AddArc(r.X, r.Y, d, d, 180.0f, 90.0f);
    p.AddArc(r.X + r.Width - d, r.Y, d, d, 270.0f, 90.0f);
    p.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0.0f, 90.0f);
    p.AddArc(r.X, r.Y + r.Height - d, d, d, 90.0f, 90.0f);
    p.CloseFigure();
}

static void FillRound(Graphics& g, const RectF& r, REAL rad, Color c)
{
    GraphicsPath p;
    AddRound(p, r, rad);
    SolidBrush b(c);
    g.FillPath(&b, &p);
}

static void StrokeRound(Graphics& g, const RectF& r, REAL rad, Color c, REAL w)
{
    GraphicsPath p;
    AddRound(p, r, rad);
    Pen pen(c, w);
    g.DrawPath(&pen, &p);
}

static void TextAt(Graphics& g, const wchar_t* s, Font* f, Color c, REAL x, REAL y, REAL w, REAL h,
                   StringAlignment al = StringAlignmentNear)
{
    StringFormat fmt;
    fmt.SetAlignment(al);
    fmt.SetLineAlignment(StringAlignmentCenter);
    fmt.SetFormatFlags(StringFormatFlagsNoWrap);
    SolidBrush b(c);
    RectF box(x, y, w, h);
    g.DrawString(s, -1, f, box, &fmt, &b);
}

// ------------------------------------------------------------------ 放大镜

static void ApplyScale()
{
    if (!g_magOk || !g_hMag) return;
    MAGTRANSFORM xf;
    ZeroMemory(&xf, sizeof(xf));
    xf.v[0][0] = (float)g_scale;
    xf.v[1][1] = (float)g_scale;
    xf.v[2][2] = 1.0f;
    pMagSetXform(g_hMag, &xf);
}

static void UpdateSource()
{
    if (!g_magOk || !g_hMag || !g_visible) return;

    RECT hr; GetWindowRect(g_hwnd, &hr);
    int cx = (hr.left + hr.right) / 2;
    int cy = (hr.top + hr.bottom) / 2;

    int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    int vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);

    // 采集中心点不超出屏幕范围
    if (cx < vx) cx = vx;
    if (cy < vy) cy = vy;
    if (cx > vx + vw - 1) cx = vx + vw - 1;
    if (cy > vy + vh - 1) cy = vy + vh - 1;

    int inner = DiamPx() - RingPx() * 2;
    int sw = (int)std::floor(inner / g_scale + 0.5);
    if (sw < 8) sw = 8;

    RECT r;
    r.left = cx - sw / 2;
    r.top = cy - sw / 2;
    r.right = r.left + sw;
    r.bottom = r.top + sw;

    // 采集框也压回屏幕内，边缘不出现黑边
    if (r.right > vx + vw) OffsetRect(&r, vx + vw - r.right, 0);
    if (r.bottom > vy + vh) OffsetRect(&r, 0, vy + vh - r.bottom);
    if (r.left < vx) OffsetRect(&r, vx - r.left, 0);
    if (r.top < vy) OffsetRect(&r, 0, vy - r.top);

    pMagSetSource(g_hMag, &r);
}

// 圆圈可以拖到屏幕边缘外，但圆心必须留在屏幕内
static void MoveLens(int x, int y)
{
    int d = DiamPx();
    int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    int vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);

    int cx = x + d / 2;
    int cy = y + d / 2;
    if (cx < vx) cx = vx;
    if (cy < vy) cy = vy;
    if (cx > vx + vw - 1) cx = vx + vw - 1;
    if (cy > vy + vh - 1) cy = vy + vh - 1;

    SetWindowPos(g_hwnd, HWND_TOPMOST, cx - d / 2, cy - d / 2, 0, 0,
                 SWP_NOSIZE | SWP_NOACTIVATE);
    LayoutChip();
    UpdateSource();
}

static void LayoutChip()
{
    if (!g_hChip) return;
    RECT hr; GetWindowRect(g_hwnd, &hr);
    int d = DiamPx();
    int c = ChipPx();
    REAL R = d / 2.0f;
    REAL dist = R + c * 0.18f;
    REAL cx = hr.left + R + dist * 0.7071f;
    REAL cy = hr.top + R - dist * 0.7071f;
    SetWindowPos(g_hChip, HWND_TOPMOST,
                 (int)(cx - c / 2.0f), (int)(cy - c / 2.0f), c, c,
                 SWP_NOACTIVATE);
    HRGN rgn = CreateEllipticRgn(0, 0, c + 1, c + 1);
    if (rgn) SetWindowRgn(g_hChip, rgn, TRUE);
}

static void ApplyGeometry()
{
    int d = DiamPx();
    int ring = RingPx();
    int inner = d - ring * 2;

    RECT wr; GetWindowRect(g_hwnd, &wr);
    SetWindowPos(g_hwnd, nullptr, wr.left, wr.top, d, d, SWP_NOZORDER | SWP_NOACTIVATE);

    HRGN rgn = CreateEllipticRgn(0, 0, d + 1, d + 1);
    if (rgn) SetWindowRgn(g_hwnd, rgn, TRUE);

    if (g_hMag) {
        SetWindowPos(g_hMag, nullptr, ring, ring, inner, inner, SWP_NOZORDER | SWP_NOACTIVATE);
        HRGN r2 = CreateEllipticRgn(0, 0, inner + 1, inner + 1);
        if (r2) SetWindowRgn(g_hMag, r2, TRUE);
        ApplyScale();
        // 把自己和关闭按钮从放大内容里排除，避免“镜中镜”
        if (pMagSetFilter) {
            HWND ex[2];
            int n = 0;
            if (g_hwnd) ex[n++] = g_hwnd;
            if (g_hChip) ex[n++] = g_hChip;
            pMagSetFilter(g_hMag, MW_FILTERMODE_EXCLUDE, n, ex);
        }
    }
    LayoutChip();
    UpdateSource();
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

static void SetZoom(double v)
{
    if (v < kMinScale) v = kMinScale;
    if (v > kMaxScale) v = kMaxScale;
    g_scale = v;
    ApplyScale();
    UpdateSource();
    if (g_hSet) InvalidateRect(g_hSet, nullptr, FALSE);
}

// ------------------------------------------------------------------ 圆圈窗口

static void BeginDrag(HWND h)
{
    g_dragging = true;
    GetCursorPos(&g_dragMouse);
    GetWindowRect(g_hwnd, &g_dragRect);
    SetCapture(h);
}

static void DragMove()
{
    if (!g_dragging) return;
    POINT pt; GetCursorPos(&pt);
    MoveLens(g_dragRect.left + pt.x - g_dragMouse.x,
             g_dragRect.top + pt.y - g_dragMouse.y);
}

static void EndDrag()
{
    if (g_dragging) { g_dragging = false; ReleaseCapture(); }
}

// 放大镜控件内部也要能拖动 / 右键 / 滚轮
static LRESULT CALLBACK MagProc(HWND h, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_LBUTTONDOWN: BeginDrag(h); return 0;
    case WM_MOUSEMOVE:   DragMove(); return 0;
    case WM_LBUTTONUP:   EndDrag(); return 0;
    case WM_RBUTTONUP:   OpenSettings(); return 0;
    case WM_MOUSEWHEEL:
        SetZoom(g_scale + (GET_WHEEL_DELTA_WPARAM(wParam) > 0 ? 0.5 : -0.5));
        return 0;
    }
    return CallWindowProcW(g_oldMagProc, h, msg, wParam, lParam);
}

static LRESULT CALLBACK LensProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_CREATE: {
        int d = DiamPx(), ring = RingPx(), inner = d - ring * 2;
        if (g_magOk) {
            g_hMag = CreateWindowExW(0, L"Magnifier", L"", WS_CHILD | WS_VISIBLE,
                                     ring, ring, inner, inner, hwnd, nullptr, g_hinst, nullptr);
            if (g_hMag) {
                g_oldMagProc = (WNDPROC)SetWindowLongPtrW(g_hMag, GWLP_WNDPROC, (LONG_PTR)MagProc);
            }
        }
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT rc; GetClientRect(hwnd, &rc);
        {
            Graphics g(dc);
            g.SetSmoothingMode(SmoothingModeAntiAlias);
            g.SetPixelOffsetMode(PixelOffsetModeHalf);
            if (g_magOk) {
                LinearGradientBrush br(PointF(0, 0), PointF((REAL)rc.right, (REAL)rc.bottom),
                                       Color(255, 79, 209, 255), Color(255, 122, 128, 255));
                g.FillRectangle(&br, 0, 0, rc.right, rc.bottom);
                Pen edge(Color(170, 8, 10, 16), SF(1.4f));
                g.DrawEllipse(&edge, SF(0.7f), SF(0.7f),
                              rc.right - SF(1.4f), rc.bottom - SF(1.4f));
            } else {
                // 回退：直接抓屏
                int w = rc.right, h = rc.bottom;
                if (!g_memDC || g_memW != w || g_memH != h) {
                    if (g_memDC) { if (g_oldBmp) SelectObject(g_memDC, g_oldBmp); DeleteDC(g_memDC); g_memDC = nullptr; }
                    if (g_memBmp) { DeleteObject(g_memBmp); g_memBmp = nullptr; }
                    HDC s = GetDC(nullptr);
                    g_memDC = CreateCompatibleDC(s);
                    ReleaseDC(nullptr, s);
                    BITMAPINFO bi; ZeroMemory(&bi, sizeof(bi));
                    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                    bi.bmiHeader.biWidth = w; bi.bmiHeader.biHeight = -h;
                    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
                    void* bits = nullptr;
                    g_memBmp = CreateDIBSection(g_memDC, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
                    g_oldBmp = SelectObject(g_memDC, g_memBmp);
                    g_memW = w; g_memH = h;
                }
                POINT pt; GetCursorPos(&pt);
                int sw = (int)std::floor(w / g_scale + 0.5);
                HDC s = GetDC(nullptr);
                SetStretchBltMode(g_memDC, HALFTONE);
                SetBrushOrgEx(g_memDC, 0, 0, nullptr);
                StretchBlt(g_memDC, 0, 0, w, h, s, pt.x - sw / 2, pt.y - sw / 2, sw, sw, SRCCOPY);
                ReleaseDC(nullptr, s);
                BitBlt(dc, 0, 0, w, h, g_memDC, 0, 0, SRCCOPY);
                Pen edge(Color(255, 79, 209, 255), SF(4.0f));
                g.DrawEllipse(&edge, SF(2.0f), SF(2.0f), w - SF(4.0f), h - SF(4.0f));
            }
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_TIMER:
        if (wParam == TIMER_SRC && g_visible) {
            UpdateSource();
            if (!g_magOk) InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_MOVE:
        LayoutChip();
        UpdateSource();
        return 0;
    case WM_LBUTTONDOWN:
        BeginDrag(hwnd);
        return 0;
    case WM_MOUSEMOVE:
        DragMove();
        return 0;
    case WM_LBUTTONUP:
        EndDrag();
        return 0;
    case WM_RBUTTONUP:
        OpenSettings();
        return 0;
    case WM_MOUSEWHEEL: {
        int d = GET_WHEEL_DELTA_WPARAM(wParam);
        SetZoom(g_scale + (d > 0 ? 0.5 : -0.5));
        return 0;
    }
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

// ------------------------------------------------------------------ 关闭按钮

static LRESULT CALLBACK ChipProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT rc; GetClientRect(hwnd, &rc);
        {
            Graphics g(dc);
            g.SetSmoothingMode(SmoothingModeAntiAlias);
            Color bg = g_hoverChip ? Color(255, 79, 209, 255) : Color(255, 22, 25, 32);
            Color fg = g_hoverChip ? Color(255, 12, 14, 20) : Color(255, 235, 240, 248);
            SolidBrush b(bg);
            g.FillEllipse(&b, (REAL)0, (REAL)0, (REAL)rc.right, (REAL)rc.bottom);
            Pen e(g_hoverChip ? Color(255, 79, 209, 255) : Color(255, 79, 209, 255), SF(1.2f));
            g.DrawEllipse(&e, SF(0.6f), SF(0.6f), rc.right - SF(1.2f), rc.bottom - SF(1.2f));
            Pen x(fg, SF(1.6f));
            x.SetStartCap(LineCapRound); x.SetEndCap(LineCapRound);
            REAL a = rc.right * 0.32f, b2 = rc.right * 0.68f;
            g.DrawLine(&x, a, a, b2, b2);
            g.DrawLine(&x, b2, a, a, b2);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_MOUSEMOVE:
        if (!g_hoverChip) {
            g_hoverChip = true;
            TRACKMOUSEEVENT tme = {sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_MOUSELEAVE:
        g_hoverChip = false;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_LBUTTONUP:
        ShowLens(false);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

// ------------------------------------------------------------------ 设置面板

static int SetW() { return Px(400); }
static int SetH() { return Px(320); }

static void LayoutSettings()
{
    int w = SetW();
    rSetClose = {w - Px(46), Px(14), w - Px(16), Px(44)};
    rZoom     = {Px(26), Px(108), w - Px(26), Px(132)};
    rSize     = {Px(26), Px(180), w - Px(26), Px(204)};
    rAuto     = {w - Px(26) - Px(50), Px(214), w - Px(26), Px(240)};
    rDone     = {w - Px(26) - Px(88), SetH() - Px(52), w - Px(26), SetH() - Px(14)};
}

static void DrawSlider(Graphics& g, RECT tr, double v, double lo, double hi)
{
    REAL x = (REAL)tr.left, w = (REAL)(tr.right - tr.left);
    REAL y = (tr.top + tr.bottom) / 2.0f;
    REAL th = SF(6.0f);
    FillRound(g, RectF(x, y - th / 2, w, th), th / 2, Color(255, 44, 49, 60));
    double t = (v - lo) / (hi - lo);
    if (t < 0) t = 0;
    if (t > 1) t = 1;
    REAL fw = (REAL)(w * t);
    if (fw > th) {
        GraphicsPath p;
        AddRound(p, RectF(x, y - th / 2, fw, th), th / 2);
        LinearGradientBrush lb(PointF(x, 0), PointF(x + w, 0),
                               Color(255, 79, 209, 255), Color(255, 122, 128, 255));
        g.FillPath(&lb, &p);
    }
    REAL kr = SF(9.0f);
    REAL kx = x + fw;
    SolidBrush shadow(Color(70, 0, 0, 0));
    g.FillEllipse(&shadow, kx - kr, y - kr + SF(1.0f), kr * 2, kr * 2);
    SolidBrush knob(Color(255, 255, 255, 255));
    g.FillEllipse(&knob, kx - kr, y - kr, kr * 2, kr * 2);
}

static void DrawToggle(Graphics& g, RECT r, bool on)
{
    RectF box((REAL)r.left, (REAL)r.top, (REAL)(r.right - r.left), (REAL)(r.bottom - r.top));
    FillRound(g, box, box.Height / 2,
              on ? Color(255, 79, 209, 255) : Color(255, 44, 49, 60));
    REAL kr = box.Height / 2 - SF(3.0f);
    REAL cx = on ? box.X + box.Width - kr - SF(3.0f) : box.X + kr + SF(3.0f);
    REAL cy = box.Y + box.Height / 2;
    SolidBrush knob(on ? Color(255, 14, 16, 22) : Color(255, 190, 198, 212));
    g.FillEllipse(&knob, cx - kr, cy - kr, kr * 2, kr * 2);
}

static void PaintSettings(HDC dc, int w, int h)
{
    Graphics g(dc);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(PixelOffsetModeHalf);
    g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);

    FillRound(g, RectF(0, 0, (REAL)w, (REAL)h), SF(14.0f), Color(255, 18, 20, 26));
    StrokeRound(g, RectF(SF(0.6f), SF(0.6f), w - SF(1.2f), h - SF(1.2f)), SF(14.0f),
                Color(255, 40, 45, 56), SF(1.2f));

    // 标题
    TextAt(g, L"放大镜设置", fTitle, Color(255, 240, 244, 250), SF(24.0f), SF(16.0f),
           SF(200.0f), SF(30.0f));
    TextAt(g, L"极简圆圈 · 鼠标指哪放大哪", fSmall, Color(255, 120, 128, 145),
           SF(24.0f), SF(44.0f), SF(300.0f), SF(20.0f));

    // 关闭
    TextAt(g, L"✕", fBody, g_hoverChip ? Color(255, 79, 209, 255) : Color(255, 140, 148, 162),
           (REAL)rSetClose.left, (REAL)rSetClose.top,
           (REAL)(rSetClose.right - rSetClose.left),
           (REAL)(rSetClose.bottom - rSetClose.top), StringAlignmentCenter);

    // 倍率
    wchar_t v[32];
    swprintf(v, 32, L"%.1f×", g_scale);
    TextAt(g, L"放大倍率", fBody, Color(255, 210, 218, 232), SF(26.0f), SF(76.0f), SF(160.0f), SF(24.0f));
    TextAt(g, v, fZoomBig, Color(255, 79, 209, 255), w - SF(90.0f), SF(74.0f), SF(64.0f), SF(26.0f),
           StringAlignmentFar);
    DrawSlider(g, rZoom, g_scale, kMinScale, kMaxScale);

    // 大小
    swprintf(v, 32, L"%d", g_diam);
    TextAt(g, L"圆圈大小", fBody, Color(255, 210, 218, 232), SF(26.0f), SF(148.0f), SF(160.0f), SF(24.0f));
    TextAt(g, v, fBody, Color(255, 79, 209, 255), w - SF(90.0f), SF(148.0f), SF(64.0f), SF(24.0f),
           StringAlignmentFar);
    DrawSlider(g, rSize, g_diam, 200, 460);

    // 开关
    TextAt(g, L"开机自动启动", fBody, Color(255, 210, 218, 232), SF(26.0f), (REAL)rAuto.top,
           SF(200.0f), (REAL)(rAuto.bottom - rAuto.top));
    DrawToggle(g, rAuto, AutoStartOn());

    // 底部按钮
    FillRound(g, RectF((REAL)rDone.left, (REAL)rDone.top,
                       (REAL)(rDone.right - rDone.left), (REAL)(rDone.bottom - rDone.top)),
              SF(8.0f), Color(255, 79, 209, 255));
    TextAt(g, L"完成", fBody, Color(255, 10, 12, 18), (REAL)rDone.left, (REAL)rDone.top,
           (REAL)(rDone.right - rDone.left), (REAL)(rDone.bottom - rDone.top),
           StringAlignmentCenter);

    TextAt(g, L"v0.9.0 测试版", fSmall, Color(255, 110, 118, 134),
           SF(26.0f), (REAL)rDone.top, SF(120.0f), (REAL)(rDone.bottom - rDone.top));
}

static void SetSliderFromX(RECT tr, int x, double lo, double hi, double* out)
{
    double t = (double)(x - tr.left) / (double)(tr.right - tr.left);
    if (t < 0) t = 0;
    if (t > 1) t = 1;
    *out = lo + t * (hi - lo);
}

static void OpenSettings()
{
    if (g_hSet) {
        ShowWindow(g_hSet, SW_SHOW);
        SetForegroundWindow(g_hSet);
        return;
    }
    int w = SetW(), h = SetH();
    RECT wa; SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    g_hSet = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"LensSettingsWnd", L"",
                             WS_POPUP, (wa.left + wa.right - w) / 2,
                             (wa.top + wa.bottom - h) / 2, w, h,
                             g_hwnd, nullptr, g_hinst, nullptr);
    if (g_hSet) {
        HRGN rgn = CreateRoundRectRgn(0, 0, w + 1, h + 1, Px(14), Px(14));
        if (rgn) SetWindowRgn(g_hSet, rgn, TRUE);
        ShowWindow(g_hSet, SW_SHOW);
        SetForegroundWindow(g_hSet);
    }
}

static LRESULT CALLBACK SettingsProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    static int dragKind = 0;   // 0 无, 1 标题拖动, 2 倍率, 3 大小
    static POINT dragPt;

    switch (msg) {
    case WM_CREATE:
        LayoutSettings();
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT rc; GetClientRect(hwnd, &rc);
        PaintSettings(dc, rc.right, rc.bottom);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_LBUTTONDOWN: {
        POINT p = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        g_hoverChip = false;
        if (PtInRect(&rSetClose, p)) { DestroyWindow(hwnd); return 0; }
        if (PtInRect(&rDone, p)) { DestroyWindow(hwnd); return 0; }
        if (PtInRect(&rAuto, p)) { SetAutoStart(!AutoStartOn()); InvalidateRect(hwnd, nullptr, FALSE); return 0; }
        RECT zr = {rZoom.left, rZoom.top - Px(12), rZoom.right, rZoom.bottom + Px(12)};
        RECT sr = {rSize.left, rSize.top - Px(12), rSize.right, rSize.bottom + Px(12)};
        if (PtInRect(&zr, p)) { dragKind = 2; SetCapture(hwnd);
            double v; SetSliderFromX(rZoom, p.x, kMinScale, kMaxScale, &v);
            SetZoom(std::floor(v * 2 + 0.5) / 2); InvalidateRect(hwnd, nullptr, FALSE); return 0; }
        if (PtInRect(&sr, p)) { dragKind = 3; SetCapture(hwnd);
            double v; SetSliderFromX(rSize, p.x, 200, 460, &v);
            g_diam = (int)((std::floor(v / 10 + 0.5) * 10)); ApplyGeometry();
            InvalidateRect(hwnd, nullptr, FALSE); return 0; }
        if (p.y < Px(64)) { dragKind = 1; SetCapture(hwnd); GetCursorPos(&dragPt); return 0; }
        return 0;
    }
    case WM_MOUSEMOVE:
        if (dragKind == 2 || dragKind == 3) {
            POINT p = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            if (dragKind == 2) {
                double v; SetSliderFromX(rZoom, p.x, kMinScale, kMaxScale, &v);
                SetZoom(std::floor(v * 2 + 0.5) / 2);
            } else {
                double v; SetSliderFromX(rSize, p.x, 200, 460, &v);
                g_diam = (int)(std::floor(v / 10 + 0.5) * 10);
                ApplyGeometry();
            }
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (dragKind == 1) {
            POINT p; GetCursorPos(&p);
            RECT rc; GetWindowRect(hwnd, &rc);
            SetWindowPos(hwnd, HWND_TOPMOST, rc.left + p.x - dragPt.x, rc.top + p.y - dragPt.y,
                         0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
            dragPt = p;
        }
        return 0;
    case WM_LBUTTONUP:
        if (dragKind) { dragKind = 0; ReleaseCapture(); }
        return 0;
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        g_hSet = nullptr;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

// ------------------------------------------------------------------ 托盘 / 显示

static void ShowLens(bool show)
{
    if (!g_hwnd) return;
    g_visible = show;
    ShowWindow(g_hwnd, show ? SW_SHOWNOACTIVATE : SW_HIDE);
    if (g_hChip) ShowWindow(g_hChip, show ? SW_SHOWNOACTIVATE : SW_HIDE);
    if (show) {
        SetWindowPos(g_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        UpdateSource();
        InvalidateRect(g_hwnd, nullptr, FALSE);
    }
}

static void AddTray()
{
    ZeroMemory(&g_nid, sizeof(g_nid));
    g_nid.cbSize = sizeof(NOTIFYICONDATAW);
    g_nid.hWnd = g_hwnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAYMSG;
    g_nid.hIcon = (HICON)LoadImageW(g_hinst, MAKEINTRESOURCEW(1), IMAGE_ICON,
                                    GetSystemMetrics(SM_CXSMICON),
                                    GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR);
    if (!g_nid.hIcon) g_nid.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    lstrcpynW(g_nid.szTip, L"文字放大镜（左键显示/隐藏）", 128);
    g_tray = Shell_NotifyIconW(NIM_ADD, &g_nid) != FALSE;
}

static void RemoveTray()
{
    if (g_tray) { Shell_NotifyIconW(NIM_DELETE, &g_nid); g_tray = false; }
}

static void TrayMenu()
{
    POINT pt; GetCursorPos(&pt);
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, 1, g_visible ? L"隐藏放大镜" : L"显示放大镜");
    AppendMenuW(m, MF_STRING, 2, L"设置…");
    AppendMenuW(m, MF_STRING, 4, L"检查更新");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, 3, L"退出");
    SetForegroundWindow(g_hwnd);
    int cmd = (int)TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, g_hwnd, nullptr);
    DestroyMenu(m);
    switch (cmd) {
    case 1: ShowLens(!g_visible); break;
    case 2: OpenSettings(); break;
    case 4: CheckUpdate(true); break;
    case 3: DestroyWindow(g_hwnd); break;
    }
}

// ------------------------------------------------------------------ 自动更新

static bool JsonStr(const std::string& s, const char* key, std::string& out)
{
    std::string k = std::string("\"") + key + "\"";
    size_t p = s.find(k);
    if (p == std::string::npos) return false;
    p = s.find(':', p);
    if (p == std::string::npos) return false;
    p = s.find('"', p);
    if (p == std::string::npos) return false;
    size_t e = s.find('"', p + 1);
    if (e == std::string::npos) return false;
    out = s.substr(p + 1, e - p - 1);
    return true;
}

static int VerNum(const std::wstring& v)
{
    int part = 0, n = 0, shift = 10000;
    for (size_t i = 0; i < v.size(); ++i) {
        wchar_t c = v[i];
        if (c >= L'0' && c <= L'9') part = part * 10 + (c - L'0');
        else if (c == L'.') { n += part * shift; shift /= 100; part = 0; }
    }
    return n + part * shift;
}

static std::wstring ExeDir()
{
    wchar_t p[MAX_PATH];
    GetModuleFileNameW(nullptr, p, MAX_PATH);
    wchar_t* s = wcsrchr(p, L'\\');
    if (s) *(s + 1) = 0;
    return std::wstring(p);
}

// 新版 exe 已下载好，等旧进程退出后替换并启动
static bool ApplyUpdate(const std::wstring& target)
{
    for (int i = 0; i < 60; ++i) {
        if (MoveFileExW(L"ZoomLens_new.exe", target.c_str(),
                        MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED)) {
            STARTUPINFOW si;
            PROCESS_INFORMATION pi;
            ZeroMemory(&si, sizeof(si));
            si.cb = sizeof(si);
            ZeroMemory(&pi, sizeof(pi));
            std::wstring cmd = L"\"" + target + L"\"";
            if (CreateProcessW(target.c_str(), (LPWSTR)cmd.c_str(), nullptr, nullptr,
                               FALSE, 0, nullptr, ExeDir().c_str(), &si, &pi)) {
                CloseHandle(pi.hProcess);
                CloseHandle(pi.hThread);
            }
            return true;
        }
        Sleep(400);
    }
    return false;
}

static DWORD WINAPI UpdateThread(LPVOID p)
{
    bool force = p != nullptr;
    bool ok = true;

    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    wcscat(tmp, L"zoomlens_ver.json");
    DeleteFileW(tmp);

    if (URLDownloadToFileW(nullptr, VER_JSON_URL, tmp, 0, nullptr) != S_OK) ok = false;

    std::string json;
    if (ok) {
        FILE* f = _wfopen(tmp, L"rb");
        if (f) {
            char buf[2048];
            size_t n = fread(buf, 1, sizeof(buf) - 1, f);
            buf[n] = 0;
            json = buf;
            fclose(f);
        } else ok = false;
        DeleteFileW(tmp);
    }

    std::string ver;
    if (ok && !JsonStr(json, "version", ver)) ok = false;

    std::wstring wver;
    if (ok) {
        wchar_t wb[64];
        MultiByteToWideChar(CP_UTF8, 0, ver.c_str(), -1, wb, 64);
        wver = wb;
    }

    if (!ok) {
        if (force) MessageBoxW(nullptr, L"检查更新失败，请检查网络后再试。",
                               APP_TITLE, MB_OK | MB_ICONWARNING | MB_TOPMOST);
        return 0;
    }

    if (VerNum(wver) <= VerNum(APP_VERSION)) {
        if (force) MessageBoxW(nullptr, L"当前已是最新版本。", APP_TITLE,
                               MB_OK | MB_ICONINFORMATION | MB_TOPMOST);
        return 0;
    }

    wchar_t msg[512];
    swprintf(msg, 512, L"发现新版本 v%s（当前 v%s）\n\n现在下载并更新吗？",
             wver.c_str(), APP_VERSION);
    if (MessageBoxW(nullptr, msg, L"文字放大镜 更新",
                    MB_YESNO | MB_ICONINFORMATION | MB_TOPMOST) != IDYES)
        return 0;

    std::wstring dir = ExeDir();
    std::wstring newexe = dir + L"ZoomLens_new.exe";
    DeleteFileW(newexe.c_str());
    if (URLDownloadToFileW(nullptr, VER_EXE_URL, newexe.c_str(), 0, nullptr) != S_OK) {
        DeleteFileW(newexe.c_str());
        MessageBoxW(nullptr, L"下载失败，请稍后再试。", APP_TITLE,
                    MB_OK | MB_ICONWARNING | MB_TOPMOST);
        return 0;
    }

    // 启动新版本接管替换，然后退出自己
    std::wstring target;
    wchar_t cur[MAX_PATH];
    GetModuleFileNameW(nullptr, cur, MAX_PATH);
    target = cur;

    std::wstring cmdline = L"\"" + newexe + L"\" --apply \"" + target + L"\"";
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    ZeroMemory(&pi, sizeof(pi));
    if (!CreateProcessW(newexe.c_str(), (LPWSTR)cmdline.c_str(), nullptr, nullptr,
                        FALSE, 0, nullptr, dir.c_str(), &si, &pi)) {
        MessageBoxW(nullptr, L"更新失败，请手动下载新版。", APP_TITLE,
                    MB_OK | MB_ICONWARNING | MB_TOPMOST);
        return 0;
    }
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);

    PostMessageW(g_hwnd, WM_CLOSE, 0, 0);
    return 0;
}

static void CheckUpdate(bool force)
{
    static bool busy = false;
    if (busy) return;
    busy = true;
    HANDLE h = CreateThread(nullptr, 0, UpdateThread, force ? (LPVOID)1 : nullptr, 0, nullptr);
    if (h) CloseHandle(h);
    busy = false;
}

// ------------------------------------------------------------------ 入口

int APIENTRY WinMain(HINSTANCE hInst, HINSTANCE, LPSTR, int)
{
    g_hinst = hInst;

    // 更新接管：等旧版本退出后替换文件并重启
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv && argc >= 3 && _wcsicmp(argv[1], L"--apply") == 0) {
        std::wstring target = argv[2];
        LocalFree(argv);
        ApplyUpdate(target);
        return 0;
    }
    if (argv) LocalFree(argv);

    HANDLE mu = CreateMutexW(nullptr, TRUE, L"WenZiFangDaJing_SingleInstance");
    if (mu && GetLastError() == ERROR_ALREADY_EXISTS) return 0;

    SetDpiAware();
    g_dpi = SystemDpi();

    GdiplusStartupInput gsi;
    if (GdiplusStartup(&g_gdip, &gsi, nullptr) != Ok) return 1;
    CreateFonts();

    HMODULE mag = LoadLibraryW(L"Magnification.dll");
    if (mag) {
        pMagInit      = (BOOL (WINAPI*)())GetProcAddress(mag, "MagInitialize");
        pMagUninit    = (BOOL (WINAPI*)())GetProcAddress(mag, "MagUninitialize");
        pMagSetSource = (BOOL (WINAPI*)(HWND, const RECT*))GetProcAddress(mag, "MagSetWindowSource");
        pMagSetXform  = (BOOL (WINAPI*)(HWND, const MAGTRANSFORM*))GetProcAddress(mag, "MagSetWindowTransform");
        pMagSetFilter = (BOOL (WINAPI*)(HWND, DWORD, int, const HWND*))GetProcAddress(mag, "MagSetWindowFilterList");
        if (pMagInit && pMagInit()) g_magOk = true;
    }

    WNDCLASSEXW wc; ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = LensProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_HAND);
    wc.hIcon = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON,
                                 GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0);
    wc.hIconSm = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON,
                                   GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    wc.lpszClassName = L"LensHostWnd";
    RegisterClassExW(&wc);

    WNDCLASSEXW wc2; ZeroMemory(&wc2, sizeof(wc2));
    wc2.cbSize = sizeof(wc2);
    wc2.lpfnWndProc = ChipProc;
    wc2.hInstance = hInst;
    wc2.hCursor = LoadCursorW(nullptr, IDC_HAND);
    wc2.lpszClassName = L"LensChipWnd";
    RegisterClassExW(&wc2);

    WNDCLASSEXW wc3; ZeroMemory(&wc3, sizeof(wc3));
    wc3.cbSize = sizeof(wc3);
    wc3.lpfnWndProc = SettingsProc;
    wc3.hInstance = hInst;
    wc3.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc3.lpszClassName = L"LensSettingsWnd";
    RegisterClassExW(&wc3);

    RECT wa; SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int d = DiamPx();

    g_hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                             L"LensHostWnd", APP_TITLE, WS_POPUP,
                             wa.right - d - Px(60), (wa.top + wa.bottom - d) / 2,
                             d, d, nullptr, nullptr, hInst, nullptr);
    if (!g_hwnd) return 1;

    g_hChip = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                              L"LensChipWnd", L"", WS_POPUP, 0, 0, ChipPx(), ChipPx(),
                              g_hwnd, nullptr, hInst, nullptr);

    ApplyGeometry();
    LoadCfg();

    ShowWindow(g_hwnd, SW_SHOWNOACTIVATE);
    ShowWindow(g_hChip, SW_SHOWNOACTIVATE);
    LayoutChip();
    UpdateSource();
    SetTimer(g_hwnd, TIMER_SRC, 400, nullptr);

    RegisterHotKey(g_hwnd, HOT_SHOW, MOD_CONTROL | MOD_ALT, 'M');

    RegisterHotKey(g_hwnd, HOT_IN, MOD_CONTROL | MOD_ALT, VK_OEM_PLUS);
    RegisterHotKey(g_hwnd, HOT_OUT, MOD_CONTROL | MOD_ALT, VK_OEM_MINUS);
    RegisterHotKey(g_hwnd, HOT_QUIT, MOD_CONTROL | MOD_ALT, 'Q');

    AddTray();

    CheckUpdate(false);

    if (wcsstr(GetCommandLineW(), L"--settings")) OpenSettings();

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        if (msg.message == WM_HOTKEY) {
            switch (msg.wParam) {
            case HOT_SHOW:   ShowLens(!g_visible); continue;

            case HOT_IN:     SetZoom(g_scale + 0.5); continue;
            case HOT_OUT:    SetZoom(g_scale - 0.5); continue;
            case HOT_QUIT:   DestroyWindow(g_hwnd); continue;
            }
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    SaveCfg();
    KillTimer(g_hwnd, TIMER_SRC);
    RemoveTray();
    if (g_magOk && pMagUninit) pMagUninit();
    delete fTitle; delete fBody; delete fSmall; delete fZoomBig;
    GdiplusShutdown(g_gdip);
    if (mu) CloseHandle(mu);
    return 0;
}
