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
#include "sha256.h"
#include "guard_common.h"

#ifndef LOAD_LIBRARY_SEARCH_APPLICATION_DIR
#define LOAD_LIBRARY_SEARCH_APPLICATION_DIR 0x00000200
#endif
#ifndef LOAD_LIBRARY_SEARCH_SYSTEM32
#define LOAD_LIBRARY_SEARCH_SYSTEM32 0x00000800
#endif

using namespace Gdiplus;

#define APP_TITLE     L"文字放大镜"
#define APP_VERSION   L"1.1.4"
#define VER_JSON_URL  L"https://raw.githubusercontent.com/1lbh1/ZoomLens/main/version.json"
#define VER_EXE_URL   L"https://github.com/1lbh1/ZoomLens/releases/latest/download/ZoomLens.exe"
// 整包更新：主程序 + 完整性校验 + 自动修复 + 卸载程序 + DLL + guard.manifest 一起换，
// 只换 exe 会让清单哈希对不上，下次启动就会被完整性闸门拦住（v1.1.0 的 bug）
#define VER_ZIP_URL   L"https://gh-proxy.com/https://github.com/1lbh1/ZoomLens/releases/download/v1.1.6/ZoomLens.zip"
#define VER_JSON_API   L"https://api.github.com/repos/1lbh1/ZoomLens/contents/version.json"
#define VER_JSON_PROXY L"https://gh-proxy.com/https://raw.githubusercontent.com/1lbh1/ZoomLens/main/version.json"
#define VER_JSON_CDN  L"https://cdn.jsdelivr.net/gh/1lbh1/ZoomLens@main/version.json"
#define VER_ZIP_CDN   L"https://cdn.jsdelivr.net/gh/1lbh1/ZoomLens@main/update/ZoomLens.zip"
#define WM_TRAYMSG    (WM_APP + 1)
#define TIMER_SRC     1

#define HOT_SHOW      1
#define HOT_FOLLOW    2   // 预留
#define HOT_IN        3
#define HOT_OUT       4
#define HOT_QUIT      5

// ------------------------------------------------------------------ 状态

static HWND      g_hwnd   = nullptr;   // 圆圈宿主窗口
static HWND      g_hChip  = nullptr;   // 关闭按钮
static HWND      g_hSet   = nullptr;   // 设置面板
static HINSTANCE g_hinst  = nullptr;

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

// 设置面板控件区
static RECT rSetClose, rZoom, rSize, rAuto, rDone;

// 抓屏缓冲（源分辨率，1:1 抓下来，再高质量放大绘制）
static HDC     g_memDC = nullptr;
static HBITMAP g_memBmp = nullptr;
static HGDIOBJ g_oldBmp = nullptr;
static void*   g_memBits = nullptr;
static int     g_memStride = 0;
static int     g_memW = 0, g_memH = 0;
static bool    g_srcOk = false;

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
static void TrayMenu();
static void LayoutChip();
static void ApplyGeometry();
static void UpdateSource();
static void SetZoom(double v);
static void DoUpdateFlow(bool interactive);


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
    bool on = RegQueryValueExW(k, L"文字放大镜完整性校验", nullptr, &type, (BYTE*)buf, &cb) == ERROR_SUCCESS;
    if (!on) on = RegQueryValueExW(k, APP_TITLE, nullptr, &type, (BYTE*)buf, &cb) == ERROR_SUCCESS;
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
        // 开机启动的应该是完整性校验程序，校验通过后它再拉起放大镜
        wchar_t guard[MAX_PATH];
        GetModuleFileNameW(nullptr, guard, MAX_PATH);
        wchar_t* p = wcsrchr(guard, L'\\');
        if (p) *(p + 1) = 0;
        wcscat_s(guard, L"完整性校验.exe");
        if (GetFileAttributesW(guard) == INVALID_FILE_ATTRIBUTES) {
            GetModuleFileNameW(nullptr, guard, MAX_PATH);
        }
        wchar_t val[MAX_PATH + 8];
        swprintf(val, MAX_PATH + 8, L"\"%s\"", guard);
        RegSetValueExW(k, L"文字放大镜完整性校验", 0, REG_SZ, (const BYTE*)val,
                       (DWORD)((wcslen(val) + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteValueW(k, L"文字放大镜完整性校验");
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

// ------------------------------------------------------------------ 抓屏放大

// 源缓冲按抓取尺寸重建（24bpp，GDI+ 直接当不透明位图用）
static bool EnsureSrcBuffer(int w, int h)
{
    if (g_memDC && g_memW == w && g_memH == h) return true;
    if (g_memDC) {
        if (g_oldBmp) SelectObject(g_memDC, g_oldBmp);
        DeleteDC(g_memDC);
        g_memDC = nullptr;
        g_oldBmp = nullptr;
    }
    if (g_memBmp) { DeleteObject(g_memBmp); g_memBmp = nullptr; }
    g_memBits = nullptr;

    HDC s = GetDC(nullptr);
    g_memDC = CreateCompatibleDC(s);
    ReleaseDC(nullptr, s);
    if (!g_memDC) return false;

    BITMAPINFO bi;
    ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 24;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    g_memBmp = CreateDIBSection(g_memDC, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!g_memBmp) {
        DeleteDC(g_memDC);
        g_memDC = nullptr;
        return false;
    }
    // 平时不让位图挂在 DC 上：GDI+ 从 HBITMAP 建 Bitmap 时要求位图未被选进 DC
    g_oldBmp = SelectObject(g_memDC, g_memBmp);
    SelectObject(g_memDC, g_oldBmp);

    g_memBits   = bits;
    g_memStride = ((w * 3 + 3) / 4) * 4;
    g_memW = w;
    g_memH = h;
    return true;
}

static void UpdateSource()
{
    if (!g_visible || !g_hwnd) return;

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
    if (sw < 16) sw = 16;
    if (sw > inner) sw = inner;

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

    if (!EnsureSrcBuffer(sw, sw)) { g_srcOk = false; return; }

    HDC s = GetDC(nullptr);
    if (!s) { g_srcOk = false; return; }
    HGDIOBJ prev = SelectObject(g_memDC, g_memBmp);
    BOOL ok = BitBlt(g_memDC, 0, 0, sw, sw, s, r.left, r.top, SRCCOPY | CAPTUREBLT);
    SelectObject(g_memDC, prev);
    ReleaseDC(nullptr, s);
    g_srcOk = ok != FALSE;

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

    RECT wr; GetWindowRect(g_hwnd, &wr);
    SetWindowPos(g_hwnd, nullptr, wr.left, wr.top, d, d, SWP_NOZORDER | SWP_NOACTIVATE);

    HRGN rgn = CreateEllipticRgn(0, 0, d + 1, d + 1);
    if (rgn) SetWindowRgn(g_hwnd, rgn, TRUE);

    LayoutChip();
    UpdateSource();
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

static void SetZoom(double v)
{
    if (v < kMinScale) v = kMinScale;
    if (v > kMaxScale) v = kMaxScale;
    g_scale = v;
    UpdateSource();
    InvalidateRect(g_hwnd, nullptr, FALSE);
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

static LRESULT CALLBACK LensProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        int d = rc.right < rc.bottom ? rc.right : rc.bottom;
        int ring = RingPx();
        int inner = d - ring * 2;
        if (inner < 8) inner = 8;

        Graphics g(dc);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(PixelOffsetModeHalf);

        // 外环：整圆渐变，中间会被放大画面盖住
        LinearGradientBrush br(PointF(0, 0), PointF((REAL)rc.right, (REAL)rc.bottom),
                               Color(255, 79, 209, 255), Color(255, 122, 128, 255));
        g.FillEllipse(&br, 0.0f, 0.0f, (REAL)d - 1.0f, (REAL)d - 1.0f);

        // 中间：把抓到的画面高质量放大
        if (g_srcOk && g_memBits && g_memW > 0) {
            GraphicsPath clip;
            clip.AddEllipse(RectF((REAL)ring, (REAL)ring, (REAL)inner, (REAL)inner));
            g.SetClip(&clip);
            g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
            Bitmap bmp(g_memW, g_memH, g_memStride, PixelFormat24bppRGB, (BYTE*)g_memBits);
            if (bmp.GetLastStatus() == Ok) {
                g.DrawImage(&bmp, RectF((REAL)ring, (REAL)ring, (REAL)inner, (REAL)inner),
                            0.0f, 0.0f, (REAL)g_memW, (REAL)g_memH, UnitPixel);
            }
            g.ResetClip();
        }

        Pen edge(Color(170, 8, 10, 16), SF(1.4f));
        g.DrawEllipse(&edge, SF(0.7f), SF(0.7f), d - SF(1.4f), d - SF(1.4f));

        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_TIMER:
        if (wParam == TIMER_SRC && g_visible) {
            UpdateSource();
            InvalidateRect(hwnd, nullptr, FALSE);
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
    case WM_TRAYMSG:
        // 左键：显示 / 隐藏；右键：菜单（设置、检查更新、退出）
        switch (LOWORD(lParam)) {
        case WM_LBUTTONUP:
        case WM_LBUTTONDBLCLK:
            ShowLens(!g_visible);
            return 0;
        case WM_RBUTTONUP:
        case WM_CONTEXTMENU:
            TrayMenu();
            return 0;
        }
        return 0;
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

    TextAt(g, L"v" APP_VERSION L" 测试版", fSmall, Color(255, 110, 118, 134),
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
    g_hSet = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_COMPOSITED, L"LensSettingsWnd", L"",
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
        HDC wdc = BeginPaint(hwnd, &ps);
        RECT rc; GetClientRect(hwnd, &rc);
        int bw = rc.right > 0 ? rc.right : 1;
        int bh = rc.bottom > 0 ? rc.bottom : 1;
        HDC mdc = CreateCompatibleDC(wdc);
        HBITMAP mbmp = CreateCompatibleBitmap(wdc, bw, bh);
        HGDIOBJ oldb = SelectObject(mdc, mbmp);
        PaintSettings(mdc, bw, bh);
        BitBlt(wdc, 0, 0, bw, bh, mdc, 0, 0, SRCCOPY);
        SelectObject(mdc, oldb); DeleteObject(mbmp); DeleteDC(mdc);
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
    case 4: DoUpdateFlow(true); break;
    case 3: DestroyWindow(g_hwnd); break;
    }
}

// ------------------------------------------------------------------ 启动检查 / 自动更新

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

static std::string B64Dec(const std::string& in)
{
    static const char* T = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    int map[256];
    for (int i = 0; i < 256; ++i) map[i] = -1;
    for (int i = 0; i < 64; ++i) map[(unsigned char)T[i]] = i;
    std::string out; int buf = 0, bits = 0;
    for (size_t i = 0; i < in.size(); ++i) {
        unsigned char ch = (unsigned char)in[i];
        if (ch == 0x3D) break;
        int v = map[ch]; if (v < 0) continue;
        buf = (buf << 6) | v; bits += 6;
        if (bits >= 8) { bits -= 8; out.push_back((char)((buf >> bits) & 0xFF)); }
    }
    return out;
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

// ------------------------------------------------------------------ 完整性校验闸门

// 启动前必须确认：校验程序活着，并且它写下的两个 bit 里「完整性通过」这一位是 1
static bool GuardGate()
{
    std::wstring dir = ExeDir();
    std::wstring guardExe = dir + L"完整性校验.exe";
    bool hasGuardFile = GetFileAttributesW(guardExe.c_str()) != INVALID_FILE_ATTRIBUTES;

    DWORD bits = 0, pid = 0;
    bool alive = ZlgReadShm(&bits, &pid) && ZlgProcAlive(pid);

    if (!alive) {
        // 没在进程列表里：问一下要不要重启校验程序
        int r = MessageBoxW(nullptr,
            L"文件完整性校验程序没有启动成功（进程列表里找不到它）。\n\n"
            L"是否重新启动完整性校验程序？",
            L"文字放大镜 · 完整性校验", MB_YESNO | MB_ICONWARNING | MB_TOPMOST);
        if (r == IDYES && hasGuardFile) {
            STARTUPINFOW si; ZeroMemory(&si, sizeof(si)); si.cb = sizeof(si);
            PROCESS_INFORMATION pi; ZeroMemory(&pi, sizeof(pi));
            std::wstring cmd = L"\"" + guardExe + L"\"";
            if (CreateProcessW(guardExe.c_str(), (LPWSTR)cmd.c_str(), nullptr, nullptr, FALSE,
                               CREATE_NO_WINDOW, nullptr, dir.c_str(), &si, &pi)) {
                CloseHandle(pi.hProcess);
                CloseHandle(pi.hThread);
            }
            for (int i = 0; i < 60; ++i) {     // 最多等 6 秒
                Sleep(100);
                if (ZlgReadShm(&bits, &pid) && ZlgProcAlive(pid)) { alive = true; break; }
            }
        } else if (r != IDYES) {
            MessageBoxW(nullptr,
                L"文件完整性校验未通过。\n\n程序将退出，不会带着不确定的文件继续运行。",
                L"文字放大镜 · 已退出", MB_OK | MB_ICONERROR | MB_TOPMOST);
            return false;
        }
    }

    if (!alive) {
        MessageBoxW(nullptr,
            L"文件完整性校验程序启动失败，内存里读不到校验结果。\n\n"
            L"可以手动运行目录里的「完整性校验.exe」，或者用「自动修复.exe」重新下载一份。\n"
            L"程序现在会退出。",
            L"文字放大镜 · 校验失败", MB_OK | MB_ICONERROR | MB_TOPMOST);
        return false;
    }

    if ((bits & ZLG_BIT_OK) == 0) {
        int r = MessageBoxW(nullptr,
            L"文件完整性校验未通过：目录里有文件被改动、损坏或者缺失。\n\n"
            L"是否启动「自动修复」重新下载一份完整程序？",
            L"文字放大镜 · 校验失败", MB_YESNO | MB_ICONERROR | MB_TOPMOST);
        if (r == IDYES) {
            std::wstring rep = dir + L"自动修复.exe";
            if (GetFileAttributesW(rep.c_str()) != INVALID_FILE_ATTRIBUTES)
                ShellExecuteW(nullptr, L"open", rep.c_str(), nullptr, dir.c_str(), SW_SHOWNORMAL);
            else
                MessageBoxW(nullptr,
                    L"目录里没有找到「自动修复.exe」。请到 GitHub Releases 重新下载完整压缩包。",
                    L"文字放大镜 · 校验失败", MB_OK | MB_ICONWARNING | MB_TOPMOST);
        }
        return false;
    }
    return true;
}

static bool StartsWithI(const std::wstring& s, const std::wstring& head)
{
    if (s.size() < head.size()) return false;
    return _wcsnicmp(s.c_str(), head.c_str(), head.size()) == 0;
}

// 更新接管：只允许替换同目录下的本程序 exe，其它一律拒绝
static bool ApplyUpdate(const std::wstring& target)
{
    wchar_t self[MAX_PATH];
    if (!GetModuleFileNameW(nullptr, self, MAX_PATH)) return false;

    wchar_t tfull[MAX_PATH];
    if (!GetFullPathNameW(target.c_str(), MAX_PATH, tfull, nullptr)) return false;

    std::wstring selfPath(self), targetPath(tfull);
    std::wstring selfDir  = selfPath.substr(0, selfPath.find_last_of(L"\\/") + 1);
    std::wstring targetDir = targetPath.substr(0, targetPath.find_last_of(L"\\/") + 1);
    if (_wcsicmp(selfDir.c_str(), targetDir.c_str()) != 0) return false;
    if (_wcsicmp(tfull, self) == 0) return false;

    std::wstring name = targetPath.substr(targetPath.find_last_of(L"\\/") + 1);
    if (!(StartsWithI(name, L"ZoomLens") || StartsWithI(name, L"文字放大镜"))) return false;

    bool moved = false;
    for (int i = 0; i < 75 && !moved; ++i) {
        moved = MoveFileExW(self, tfull, MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED) != 0;
        if (!moved) Sleep(400);
    }
    if (!moved) return false;

    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    ZeroMemory(&pi, sizeof(pi));
    std::wstring cmd = L"\"" + targetPath + L"\"";
    if (CreateProcessW(tfull, (LPWSTR)cmd.c_str(), nullptr, nullptr, FALSE, 0, nullptr,
                       selfDir.c_str(), &si, &pi)) {
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }
    return true;
}

// ---------------------------------------------------------------- 整包更新

static void RmDir(const std::wstring& path)
{
    std::wstring pat = path + L"*";
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pat.c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (fd.cFileName[0] == L'.' &&
                (fd.cFileName[1] == 0 || (fd.cFileName[1] == L'.' && fd.cFileName[2] == 0))) continue;
            std::wstring p = path + fd.cFileName;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                RmDir(p + L"\\");
            } else {
                SetFileAttributesW(p.c_str(), FILE_ATTRIBUTE_NORMAL);
                DeleteFileW(p.c_str());
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(path.c_str());
}

static bool UnzipTo(const std::wstring& zip, const std::wstring& outDir)
{
    CreateDirectoryW(outDir.c_str(), nullptr);
    std::wstring cmd = L"tar.exe -xf \"" + zip + L"\" -C \"" + outDir + L"\"";
    STARTUPINFOW si; ZeroMemory(&si, sizeof(si)); si.cb = sizeof(si);
    PROCESS_INFORMATION pi; ZeroMemory(&pi, sizeof(pi));
    std::wstring c = cmd;
    if (!CreateProcessW(nullptr, (LPWSTR)c.c_str(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                        nullptr, nullptr, &si, &pi)) return false;
    WaitForSingleObject(pi.hProcess, 120000);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
    return code == 0 &&
           GetFileAttributesW((outDir + L"文字放大镜.exe").c_str()) != INVALID_FILE_ATTRIBUTES;
}

// 用解压出来的新版本覆盖安装目录：除了 ini 配置和清单，其余全换，清单最后写
static bool ApplyUpdatePkg(const std::wstring& targetDirIn)
{
    wchar_t self[MAX_PATH] = L"";
    if (!GetModuleFileNameW(nullptr, self, MAX_PATH)) return false;
    std::wstring selfPath(self);
    std::wstring selfDir = selfPath.substr(0, selfPath.find_last_of(L"\\/") + 1);

    std::wstring dir = targetDirIn;
    if (dir.empty()) return false;
    if (dir[dir.size() - 1] != L'\\') dir += L'\\';
    if (_wcsicmp(selfDir.c_str(), dir.c_str()) == 0) return false;   // 自己就在目标目录里，别自我覆盖

    DWORD start = GetTickCount();
    bool ok = false;
    for (;;) {
        bool allOk = true;
        WIN32_FIND_DATAW fd;
        std::wstring pat = selfDir + L"*";
        HANDLE h = FindFirstFileW(pat.c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) return false;
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            if (_wcsicmp(fd.cFileName, L"ZoomLens.ini") == 0) continue;
            if (_wcsicmp(fd.cFileName, L"guard.manifest") == 0) continue;
            std::wstring s = selfDir + fd.cFileName;
            std::wstring d = dir + fd.cFileName;
            if (!CopyFileW(s.c_str(), d.c_str(), FALSE)) allOk = false;
        } while (FindNextFileW(h, &fd));
        FindClose(h);
        if (allOk) { ok = true; break; }
        if (GetTickCount() - start > 60000) break;   // 最多等旧进程 60 秒退出
        Sleep(500);
    }
    if (!ok) return false;

    CopyFileW((selfDir + L"guard.manifest").c_str(), (dir + L"guard.manifest").c_str(), FALSE);

    STARTUPINFOW si; PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si)); si.cb = sizeof(si);
    ZeroMemory(&pi, sizeof(pi));
    std::wstring exe = dir + L"文字放大镜.exe";
    std::wstring cmd = L"\"" + exe + L"\"";
    CreateProcessW(exe.c_str(), (LPWSTR)cmd.c_str(), nullptr, nullptr, FALSE, 0, nullptr, dir.c_str(), &si, &pi);
    if (pi.hProcess) CloseHandle(pi.hProcess);
    if (pi.hThread) CloseHandle(pi.hThread);
    return true;
}
// ------------------------------------------------------------------ 启动面板

#define WM_UPD_REFRESH (WM_APP + 20)
#define TIMER_MARQUEE  9

static HWND             g_splash = nullptr;
static CRITICAL_SECTION g_updCs;
static bool             g_updCsInit = false;
static wchar_t          g_updText[192] = L"正在检查更新…";
static int              g_updProg = -1;
static int              g_marquee = 0;
static HANDLE           g_updDone = nullptr;
static volatile LONG    g_updAbort = 0;
static volatile LONG    g_updApplied = 0;
static volatile LONG    g_updErr = 0;
static bool             g_updBusy = false;

static void UpdText(const wchar_t* s)
{
    if (g_updCsInit) EnterCriticalSection(&g_updCs);
    wcsncpy(g_updText, s, 191);
    g_updText[191] = 0;
    if (g_updCsInit) LeaveCriticalSection(&g_updCs);
    if (g_splash) InvalidateRect(g_splash, nullptr, FALSE);
}

static void UpdProg(int v)
{
    if (g_updCsInit) EnterCriticalSection(&g_updCs);
    g_updProg = v;
    if (g_updCsInit) LeaveCriticalSection(&g_updCs);
    if (g_splash) InvalidateRect(g_splash, nullptr, FALSE);
}

static void PaintSplash(HDC dc, int w, int h)
{
    Graphics g(dc);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);

    FillRound(g, RectF(0, 0, (REAL)w, (REAL)h), SF(15.0f), Color(255, 18, 20, 26));
    StrokeRound(g, RectF(0.7f, 0.7f, (REAL)w - 1.4f, (REAL)h - 1.4f), SF(15.0f),
                Color(255, 40, 45, 56), SF(1.2f));

    REAL cx = SF(48.0f), cy = (REAL)h / 2.0f - SF(12.0f), r = SF(16.0f);
    Pen ring(Color(255, 79, 209, 255), SF(2.6f));
    g.DrawEllipse(&ring, cx - r, cy - r, r * 2, r * 2);
    Pen handle(Color(255, 79, 209, 255), SF(2.6f));
    g.DrawLine(&handle, cx + r * 0.70f, cy + r * 0.70f, cx + r * 1.55f, cy + r * 1.55f);

    TextAt(g, APP_TITLE, fTitle, Color(255, 240, 244, 250),
           SF(80.0f), SF(24.0f), SF(240.0f), SF(28.0f));
    TextAt(g, L"v" APP_VERSION, fSmall, Color(255, 120, 128, 145),
           (REAL)w - SF(140.0f), SF(24.0f), SF(116.0f), SF(28.0f), StringAlignmentFar);

    wchar_t txt[192];
    int prog;
    if (g_updCsInit) EnterCriticalSection(&g_updCs);
    wcscpy(txt, g_updText);
    prog = g_updProg;
    if (g_updCsInit) LeaveCriticalSection(&g_updCs);

    TextAt(g, txt, fBody, Color(255, 176, 186, 202),
           SF(80.0f), SF(62.0f), (REAL)w - SF(112.0f), SF(26.0f));

    REAL bx = SF(80.0f), bw = (REAL)w - SF(160.0f);
    REAL by = (REAL)h - SF(36.0f), bh = SF(4.0f);
    FillRound(g, RectF(bx, by, bw, bh), bh / 2, Color(255, 34, 38, 48));

    GraphicsPath clip;
    AddRound(clip, RectF(bx, by, bw, bh), bh / 2);
    g.SetClip(&clip);
    if (prog < 0) {
        REAL seg = bw * 0.30f;
        REAL span = bw + seg;
        REAL x = bx - seg + fmod((REAL)g_marquee * SF(10.0f), span);
        FillRound(g, RectF(x, by, seg, bh), bh / 2, Color(255, 79, 209, 255));
    } else {
        REAL p = (REAL)prog / 100.0f;
        if (p < 0.0f) p = 0.0f;
        if (p > 1.0f) p = 1.0f;
        FillRound(g, RectF(bx, by, bw * p, bh), bh / 2, Color(255, 79, 209, 255));
    }
    g.ResetClip();
}

static LRESULT CALLBACK SplashProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_TIMER:
        if (wp == TIMER_MARQUEE) { ++g_marquee; InvalidateRect(h, nullptr, FALSE); }
        return 0;
    case WM_UPD_REFRESH:
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT rc;
        GetClientRect(h, &rc);
        if (rc.right > 0 && rc.bottom > 0) {
            HDC mem = CreateCompatibleDC(dc);
            HBITMAP bmp = CreateCompatibleBitmap(dc, rc.right, rc.bottom);
            HGDIOBJ old = SelectObject(mem, bmp);
            PaintSplash(mem, rc.right, rc.bottom);
            BitBlt(dc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
            SelectObject(mem, old);
            DeleteObject(bmp);
            DeleteDC(mem);
        }
        EndPaint(h, &ps);
        return 0;
    }
    }
    return DefWindowProcW(h, msg, wp, lp);
}

static bool CreateSplashWindow()
{
    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = SplashProc;
    wc.hInstance = g_hinst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"LensSplashWnd";
    RegisterClassExW(&wc);

    int w = Px(430), h = Px(146);
    int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    g_splash = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_COMPOSITED, L"LensSplashWnd", APP_TITLE,
                               WS_POPUP, (sw - w) / 2, (sh - h) / 2, w, h,
                               nullptr, nullptr, g_hinst, nullptr);
    if (!g_splash) return false;
    HRGN rgn = CreateRoundRectRgn(0, 0, w + 1, h + 1, Px(16), Px(16));
    SetWindowRgn(g_splash, rgn, TRUE);
    ShowWindow(g_splash, SW_SHOWNOACTIVATE);
    UpdateWindow(g_splash);
    SetTimer(g_splash, TIMER_MARQUEE, 40, nullptr);
    return true;
}

static DWORD WINAPI UpdateWorker(LPVOID)
{
    UpdProg(-1);
    UpdText(L"正在检查更新…");

    std::wstring dir = ExeDir();
    std::wstring jsonPath = dir + L"version.check.json";
    DeleteFileW(jsonPath.c_str());

    // 国内直连 github/raw 基本不通，先走 jsDelivr CDN，再退回 raw
    const wchar_t* jsonUrls[5] = { VER_JSON_PROXY, VER_JSON_FAST, VER_JSON_CDN, VER_JSON_API, VER_JSON_URL };
    // 每个地址下载后先看内容里有没有 "version"：403 错误页或缓存旧页都当作失败，继续下一个
    std::string json;
    HRESULT hr = E_FAIL;
    for (int i = 0; i < 5; ++i) {
        DeleteFileW(jsonPath.c_str());
        if (URLDownloadToFileW(nullptr, jsonUrls[i], jsonPath.c_str(), 0, nullptr) != S_OK) continue;
        FILE* f = _wfopen(jsonPath.c_str(), L"rb");
        if (!f) continue;
        char buf[8192];
        size_t n = fread(buf, 1, sizeof(buf) - 1, f);
        buf[n] = 0;
        fclose(f);
        std::string raw(buf);
        if (raw.find("\"encoding\"") != std::string::npos) {
            std::string b64;
            if (JsonStr(raw, "content", b64)) { std::string d = B64Dec(b64); if (!d.empty()) raw = d; }
        }
        if (raw.find("\"version\"") == std::string::npos) continue;
        json = raw; hr = S_OK;
        break;
    }
    DeleteFileW(jsonPath.c_str());
    
std::string sver, shash;
    if (hr != S_OK || json.empty() || !JsonStr(json, "version", sver)) {
        InterlockedExchange(&g_updErr, 1);
        UpdText(L"检查更新失败，继续启动");
        Sleep(400);
        if (g_updDone) SetEvent(g_updDone);
        return 0;
    }

    wchar_t wver[64] = L"";
    MultiByteToWideChar(CP_UTF8, 0, sver.c_str(), -1, wver, 64);

    if (VerNum(wver) <= VerNum(APP_VERSION)) {
        UpdProg(100);
        wchar_t t[96];
        swprintf(t, 96, L"已是最新版本  v%s", APP_VERSION);
        UpdText(t);
        Sleep(360);
        if (g_updDone) SetEvent(g_updDone);
        return 0;
    }

    std::string szhash;
    if (!JsonStr(json, "sha256", shash) || shash.size() != 64 ||
        !JsonStr(json, "zip_sha256", szhash) || szhash.size() != 64) {
        InterlockedExchange(&g_updErr, 2);
        UpdText(L"更新清单缺少校验值");
        Sleep(400);
        if (g_updDone) SetEvent(g_updDone);
        return 0;
    }
    wchar_t whash[80] = L"";
    MultiByteToWideChar(CP_UTF8, 0, shash.c_str(), -1, whash, 80);
    wchar_t wzhash[80] = L"";
    MultiByteToWideChar(CP_UTF8, 0, szhash.c_str(), -1, wzhash, 80);

    // 下载地址以清单里的 zip_url 为准（/releases/latest 对预发布版本不生效，不能用）
    std::wstring zipUrl = VER_ZIP_URL;
    {
        std::string szurl;
        if (JsonStr(json, "zip_url", szurl) &&
            (szurl.rfind("https://github.com/1lbh1/ZoomLens/releases/download/", 0) == 0 ||
             szurl.rfind("https://cdn.jsdelivr.net/gh/1lbh1/ZoomLens@", 0) == 0 ||
             szurl.rfind("https://gh-proxy.com/https://github.com/1lbh1/ZoomLens/releases/download/", 0) == 0)) {
            wchar_t wu[512] = L"";
            MultiByteToWideChar(CP_UTF8, 0, szurl.c_str(), -1, wu, 512);
            zipUrl = wu;
        }
    }
    std::wstring zip = dir + L"ZoomLens_new.zip";
    std::wstring unpack = dir + L"_upd\\";
    bool good = false;

    for (int attempt = 1; attempt <= 2 && !good; ++attempt) {
        if (InterlockedCompareExchange(&g_updAbort, 0, 0)) {
            if (g_updDone) SetEvent(g_updDone);
            return 0;
        }
        DeleteFileW(zip.c_str());
        RmDir(unpack);

        wchar_t t[128];
        swprintf(t, 128, L"正在下载 v%s", wver);
        UpdText(t);
        UpdProg(-1);

        if (URLDownloadToFileW(nullptr, (attempt == 1 ? zipUrl.c_str() : VER_ZIP_URL), zip.c_str(), 0, nullptr) != S_OK) {
            DeleteFileW(zip.c_str());
            InterlockedExchange(&g_updErr, 4);
            continue;
        }

        UpdText(L"正在校验更新包…");
        wchar_t got[65] = L"";
        if (!zl_sha::FileHex(zip.c_str(), got) || _wcsicmp(got, wzhash) != 0) {
            DeleteFileW(zip.c_str());
            InterlockedExchange(&g_updErr, 2);
            continue;
        }

        if (!UnzipTo(zip, unpack)) {
            DeleteFileW(zip.c_str());
            RmDir(unpack);
            InterlockedExchange(&g_updErr, 5);
            continue;
        }

        std::wstring newMain = unpack + L"文字放大镜.exe";
        wchar_t h2[65] = L"";
        if (!zl_sha::FileHex(newMain.c_str(), h2) || _wcsicmp(h2, whash) != 0 ||
            GetFileAttributesW((unpack + L"guard.manifest").c_str()) == INVALID_FILE_ATTRIBUTES) {
            DeleteFileW(zip.c_str());
            RmDir(unpack);
            InterlockedExchange(&g_updErr, 2);
            continue;
        }
        good = true;
    }

    if (!good) {
        UpdText(L"更新失败");
        Sleep(400);
        if (g_updDone) SetEvent(g_updDone);
        return 0;
    }

    if (InterlockedCompareExchange(&g_updAbort, 0, 0)) {
        DeleteFileW(zip.c_str());
        RmDir(unpack);
        if (g_updDone) SetEvent(g_updDone);
        return 0;
    }

    UpdProg(100);
    UpdText(L"正在应用更新…");

    std::wstring newMain = unpack + L"文字放大镜.exe";
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    ZeroMemory(&pi, sizeof(pi));
    std::wstring cmd = L"\"" + newMain + L"\" --apply-pkg \"" + dir + L"\"";
    if (CreateProcessW(newMain.c_str(), (LPWSTR)cmd.c_str(), nullptr, nullptr, FALSE, 0,
                       nullptr, unpack.c_str(), &si, &pi)) {
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
        InterlockedExchange(&g_updApplied, 1);
    } else {
        InterlockedExchange(&g_updErr, 3);
        DeleteFileW(zip.c_str());
    }
    Sleep(120);
    if (g_updDone) SetEvent(g_updDone);
    return 0;
}
static void DoUpdateFlow(bool interactive)
{
    if (g_updBusy) return;
    g_updBusy = true;
    InterlockedExchange(&g_updAbort, 0);
    InterlockedExchange(&g_updApplied, 0);
    InterlockedExchange(&g_updErr, 0);
    UpdProg(-1);
    UpdText(L"正在检查更新…");

    if (!CreateSplashWindow()) { g_updBusy = false; return; }

    g_updDone = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE th = CreateThread(nullptr, 0, UpdateWorker, nullptr, 0, nullptr);

    DWORD start = GetTickCount();
    DWORD limit = interactive ? 180000u : 15000u;
    bool finished = false;
    for (;;) {
        if (g_updDone && WaitForSingleObject(g_updDone, 25) != WAIT_TIMEOUT) { finished = true; break; }
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        if (GetTickCount() - start > limit) {
            InterlockedExchange(&g_updAbort, 1);
            break;
        }
    }

    // 线程还在跑的时候不能关事件句柄，否则它可能 SetEvent 到一个被回收的句柄上
    if (finished && g_updDone) { CloseHandle(g_updDone); g_updDone = nullptr; }
    if (th) CloseHandle(th);
    if (g_splash) {
        KillTimer(g_splash, TIMER_MARQUEE);
        DestroyWindow(g_splash);
        g_splash = nullptr;
    }

    int err = (int)InterlockedCompareExchange(&g_updErr, 0, 0);
    bool applied = InterlockedCompareExchange(&g_updApplied, 0, 0) != 0;
    g_updBusy = false;

    if (applied) {
        if (g_hwnd) PostMessageW(g_hwnd, WM_CLOSE, 0, 0);
        return;
    }

    // 启动时只在“确实有新版但装不上”这种情况打扰用户
    if (!interactive && err != 2 && err != 3) return;

    switch (err) {
    case 0:
        MessageBoxW(g_hwnd, L"当前已是最新版本。", APP_TITLE,
                    MB_OK | MB_ICONINFORMATION | MB_TOPMOST);
        break;
    case 1:
        MessageBoxW(g_hwnd,
            L"检查更新失败，连不上更新服务器。\n\n"
            L"请确认网络正常后，在托盘菜单「检查更新」里重试。",
            L"文字放大镜 · 更新", MB_OK | MB_ICONWARNING | MB_TOPMOST);
        break;
    case 2:
        MessageBoxW(g_hwnd,
            L"安装包两次校验都没有通过。\n\n"
            L"为了不装上一个被改过或下载损坏的文件，已经把它删掉了，当前版本继续正常使用。\n\n"
            L"稍后可以在托盘菜单「检查更新」里再试一次，或者到 GitHub Releases 手动下载。",
            L"文字放大镜 · 更新失败", MB_OK | MB_ICONWARNING | MB_TOPMOST);
        break;
    case 4:
        MessageBoxW(g_hwnd,
            L"更新包没有下载完整，可能是网络中途断了。\n\n"
            L"残缺文件已删除，当前版本照常使用，稍后可以在托盘菜单「检查更新」里重试。",
            L"文字放大镜 · 更新失败", MB_OK | MB_ICONWARNING | MB_TOPMOST);
        break;
    case 5:
         MessageBoxW(g_hwnd,
             L"更新包解压失败：可能是磁盘满了，或者杀毒软件把压缩包拦了。\n\n"
             L"已经清掉残缺文件，当前版本照常使用，稍后可以在托盘菜单「检查更新」里重试。",
             L"文字放大镜 · 更新失败", MB_OK | MB_ICONWARNING | MB_TOPMOST);
         break;
    case 3:
        MessageBoxW(g_hwnd,
            L"新版本已经下载并通过校验，但没能替换正在运行的程序文件。\n\n"
            L"请先退出文字放大镜再重新打开，更新会在下次启动时自动完成。",
            L"文字放大镜 · 更新失败", MB_OK | MB_ICONWARNING | MB_TOPMOST);
        break;
    }
}

// ------------------------------------------------------------------ 入口

int APIENTRY WinMain(HINSTANCE hInst, HINSTANCE, LPSTR, int)
{
    g_hinst = hInst;

    // 安全加固：DLL 只从程序目录和 System32 找，挡掉当前目录 / PATH 劫持
    {
        HMODULE k = GetModuleHandleW(L"kernel32.dll");
        typedef BOOL (WINAPI *PFN_SDD)(DWORD);
        PFN_SDD p = (PFN_SDD)GetProcAddress(k, "SetDefaultDllDirectories");
        if (p) p(LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    }

    // 更新接管：等旧版本退出后替换文件并重启
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv && argc >= 3 && _wcsicmp(argv[1], L"--apply-pkg") == 0) {
         std::wstring target = argv[2];
         LocalFree(argv);
         ApplyUpdatePkg(target);
         return 0;
     }
    if (argv && argc >= 3 && _wcsicmp(argv[1], L"--apply") == 0) {
        std::wstring target = argv[2];
        LocalFree(argv);
        ApplyUpdate(target);
        return 0;
    }
    if (argv) LocalFree(argv);

    // 先过完整性校验闸门：校验程序没起来 / bit0 不是 1，就不启动
    if (!GuardGate()) return 0;

    HANDLE mu = CreateMutexW(nullptr, TRUE, L"WenZiFangDaJing_SingleInstance");
    if (mu && GetLastError() == ERROR_ALREADY_EXISTS) return 0;

    SetDpiAware();
    g_dpi = SystemDpi();

    GdiplusStartupInput gsi;
    if (GdiplusStartup(&g_gdip, &gsi, nullptr) != Ok) return 1;
    CreateFonts();

    InitializeCriticalSection(&g_updCs);
    g_updCsInit = true;

    // 启动前先查更新：查完（或超时）才真正显示放大镜
    DoUpdateFlow(false);
    if (InterlockedCompareExchange(&g_updApplied, 0, 0)) {
        delete fTitle; delete fBody; delete fSmall; delete fZoomBig;
        GdiplusShutdown(g_gdip);
        if (mu) CloseHandle(mu);
        return 0;
    }

    // 让抓屏时看不见圆圈自己，否则会“镜中镜”；用截图工具截屏时圆圈也不会出现
    int argc0 = 0;
    LPWSTR* argv0 = CommandLineToArgvW(GetCommandLineW(), &argc0);
    bool excludeFromCapture = true;
    for (int i = 1; argv0 && i < argc0; ++i)
        if (_wcsicmp(argv0[i], L"--nocapture") == 0) excludeFromCapture = false;
    if (argv0) LocalFree(argv0);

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

    g_hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_COMPOSITED,
                             L"LensHostWnd", APP_TITLE, WS_POPUP,
                             wa.right - d - Px(60), (wa.top + wa.bottom - d) / 2,
                             d, d, nullptr, nullptr, hInst, nullptr);
    if (!g_hwnd) return 1;

    if (excludeFromCapture) {
        // WDA_EXCLUDEFROMCAPTURE：本窗口不进入屏幕抓取结果，抓到的就是圆圈下面的画面
        SetWindowDisplayAffinity(g_hwnd, 0x00000011);
    }

    g_hChip = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_COMPOSITED,
                              L"LensChipWnd", L"", WS_POPUP, 0, 0, ChipPx(), ChipPx(),
                              g_hwnd, nullptr, hInst, nullptr);

    ApplyGeometry();
    LoadCfg();

    ShowWindow(g_hwnd, SW_SHOWNOACTIVATE);
    ShowWindow(g_hChip, SW_SHOWNOACTIVATE);
    LayoutChip();
    UpdateSource();
    SetTimer(g_hwnd, TIMER_SRC, 70, nullptr);

    RegisterHotKey(g_hwnd, HOT_SHOW, MOD_CONTROL | MOD_ALT, 'M');
    RegisterHotKey(g_hwnd, HOT_IN, MOD_CONTROL | MOD_ALT, VK_OEM_PLUS);
    RegisterHotKey(g_hwnd, HOT_OUT, MOD_CONTROL | MOD_ALT, VK_OEM_MINUS);
    RegisterHotKey(g_hwnd, HOT_QUIT, MOD_CONTROL | MOD_ALT, 'Q');

    AddTray();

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
    if (g_memDC) { if (g_oldBmp) SelectObject(g_memDC, g_oldBmp); DeleteDC(g_memDC); g_memDC = nullptr; }
    if (g_memBmp) { DeleteObject(g_memBmp); g_memBmp = nullptr; }
    delete fTitle; delete fBody; delete fSmall; delete fZoomBig;
    GdiplusShutdown(g_gdip);
    if (mu) CloseHandle(mu);
    return 0;
}
