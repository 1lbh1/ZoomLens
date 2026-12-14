// 文字放大镜 —— 卸载程序
// 清理：程序文件、运行库、配置、开机自启动项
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
#include <tlhelp32.h>
#include <oaidl.h>
#include <gdiplus.h>
#include <string>
#include <cwchar>
#include <cstdio>

using namespace Gdiplus;

#define UN_TITLE L"卸载 文字放大镜"
#define APP_TITLE L"文字放大镜"
#define APP_VERSION L"1.0.0"

static UINT      g_dpi = 96;
static ULONG_PTR g_gdip = 0;
static HWND      g_hwnd = nullptr;
static int       g_hover = 0;      // 0 无 1 取消 2 卸载
static bool      g_busy = false;
static RECT      rCancel, rRemove;
static Font*     fTitle = nullptr;
static Font*     fBody = nullptr;
static Font*     fSmall = nullptr;

static int  Px(int v) { return MulDiv(v, (int)g_dpi, 96); }
static REAL SF(REAL v) { return v * (REAL)g_dpi / 96.0f; }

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

static void PaintUI(HDC dc, int w, int h)
{
    Graphics g(dc);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);

    FillRound(g, RectF(0, 0, (REAL)w, (REAL)h), SF(14.0f), Color(255, 18, 20, 26));
    StrokeRound(g, RectF(0.7f, 0.7f, (REAL)w - 1.4f, (REAL)h - 1.4f), SF(14.0f),
                Color(255, 40, 45, 56), SF(1.2f));

    TextAt(g, UN_TITLE, fTitle, Color(255, 240, 244, 250), SF(28.0f), SF(20.0f), SF(300.0f), SF(26.0f));
    TextAt(g, L"v" APP_VERSION, fSmall, Color(255, 120, 128, 145),
           (REAL)w - SF(120.0f), SF(20.0f), SF(96.0f), SF(26.0f), StringAlignmentFar);

    TextAt(g, L"会删除下面这些东西：", fBody, Color(255, 176, 186, 202),
           SF(28.0f), SF(62.0f), (REAL)w - SF(56.0f), SF(22.0f));
    TextAt(g, L"·  程序文件与运行库 DLL", fSmall, Color(255, 140, 150, 168),
           SF(30.0f), SF(88.0f), (REAL)w - SF(60.0f), SF(20.0f));
    TextAt(g, L"·  配置文件 ZoomLens.ini", fSmall, Color(255, 140, 150, 168),
           SF(30.0f), SF(110.0f), (REAL)w - SF(60.0f), SF(20.0f));
    TextAt(g, L"·  开机自启动项", fSmall, Color(255, 140, 150, 168),
           SF(30.0f), SF(132.0f), (REAL)w - SF(60.0f), SF(20.0f));
    TextAt(g, L"其它文件不会被改动。", fSmall, Color(255, 110, 118, 134),
           SF(30.0f), SF(156.0f), (REAL)w - SF(60.0f), SF(20.0f));

    Color cBg = (g_hover == 1) ? Color(255, 34, 38, 48) : Color(255, 26, 29, 38);
    FillRound(g, RectF((REAL)rCancel.left, (REAL)rCancel.top,
                       (REAL)(rCancel.right - rCancel.left), (REAL)(rCancel.bottom - rCancel.top)),
              SF(9.0f), cBg);
    StrokeRound(g, RectF((REAL)rCancel.left + 0.6f, (REAL)rCancel.top + 0.6f,
                         (REAL)(rCancel.right - rCancel.left) - 1.2f,
                         (REAL)(rCancel.bottom - rCancel.top) - 1.2f),
                SF(9.0f), Color(255, 46, 51, 62), SF(1.2f));
    TextAt(g, L"取消", fBody, Color(255, 200, 208, 220),
           (REAL)rCancel.left, (REAL)rCancel.top,
           (REAL)(rCancel.right - rCancel.left), (REAL)(rCancel.bottom - rCancel.top),
           StringAlignmentCenter);

    Color rBg = (g_hover == 2) ? Color(255, 255, 96, 96) : Color(255, 79, 209, 255);
    FillRound(g, RectF((REAL)rRemove.left, (REAL)rRemove.top,
                       (REAL)(rRemove.right - rRemove.left), (REAL)(rRemove.bottom - rRemove.top)),
              SF(9.0f), rBg);
    TextAt(g, L"卸载", fBody, Color(255, 14, 16, 22),
           (REAL)rRemove.left, (REAL)rRemove.top,
           (REAL)(rRemove.right - rRemove.left), (REAL)(rRemove.bottom - rRemove.top),
           StringAlignmentCenter);
}

static void Layout()
{
    int w = Px(400), h = Px(224);
    rRemove = { w - Px(110), h - Px(58), w - Px(28), h - Px(22) };
    rCancel = { w - Px(206), h - Px(58), w - Px(122), h - Px(22) };
}

static bool KillApp(const std::wstring& dir);

static void DoUninstall()
{
    if (g_busy) return;
    g_busy = true;

    // 1. 清开机自启动 + 卸载登记
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
            0, KEY_SET_VALUE, &k) == ERROR_SUCCESS) {
        RegDeleteValueW(k, APP_TITLE);
        RegDeleteValueW(k, L"文字放大镜完整性校验");
        RegCloseKey(k);
    }
    RegDeleteKeyW(HKEY_CURRENT_USER,
                  L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\ZoomLens");

    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    std::wstring dir(self);
    dir = dir.substr(0, dir.find_last_of(L"\\/") + 1);

    // 2. 先让程序退出
    KillApp(dir);
    Sleep(400);

    // 3. 复制自己到临时目录，由临时副本删干净整个目录
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    std::wstring tempCopy = std::wstring(tmp) + L"zl_uninst_" +
                            std::to_wstring(GetTickCount64() % 100000) + L".exe";
    if (CopyFileW(self, tempCopy.c_str(), FALSE)) {
        std::wstring cmd = L"\"" + tempCopy + L"\" --run \"" + dir + L"\"";
        STARTUPINFOW si;
        PROCESS_INFORMATION pi;
        ZeroMemory(&si, sizeof(si));
        si.cb = sizeof(si);
        ZeroMemory(&pi, sizeof(pi));
        if (CreateProcessW(tempCopy.c_str(), (LPWSTR)cmd.c_str(), nullptr, nullptr, FALSE,
                           0, nullptr, nullptr, &si, &pi)) {
            CloseHandle(pi.hProcess);
            CloseHandle(pi.hThread);
            DestroyWindow(g_hwnd);
            return;
        }
        DeleteFileW(tempCopy.c_str());
    }

    MessageBoxW(nullptr, L"无法完成卸载：临时目录不可写。\n\n"
                         L"可以手动删除程序目录，并在「任务管理器 - 启动」里去掉本程序。",
                UN_TITLE, MB_OK | MB_ICONERROR | MB_TOPMOST);
    g_busy = false;
}

static int RunRemove(const std::wstring& dir)
{
    // 等主程序真正退出
    for (int i = 0; i < 25; ++i) {
        std::wstring exe = dir + L"文字放大镜.exe";
        if (DeleteFileW(exe.c_str())) break;
        if (GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND) break;
        Sleep(300);
    }

    static const wchar_t* names[] = {
        L"文字放大镜.exe", L"ZoomLens.exe", L"ZoomLens_new.exe", L"ZoomLens.ini",
        L"version.check.json", L"libgcc_s_seh-1.dll", L"libstdc++-6.dll",
        L"libwinpthread-1.dll", L"卸载程序.exe", L"Uninstall.exe",
        L"完整性校验.exe", L"自动修复.exe", L"guard.manifest", L"安装程序.exe"
    };

    int failed = 0;
    for (int pass = 0; pass < 2; ++pass) {
        for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
            std::wstring p = dir + names[i];
            if (!DeleteFileW(p.c_str())) {
                DWORD e = GetLastError();
                if (e != ERROR_FILE_NOT_FOUND && e != ERROR_PATH_NOT_FOUND && pass == 1) ++failed;
            }
        }
        Sleep(200);
    }

    RemoveDirectoryW(dir.c_str());

    if (failed == 0) {
        MessageBoxW(nullptr, L"已经卸载干净了：程序、配置和自启动项都清掉了。",
                    UN_TITLE, MB_OK | MB_ICONINFORMATION | MB_TOPMOST);
    } else {
        MessageBoxW(nullptr, L"卸载完成，但有个别文件正在被占用没能删除。\n\n"
                             L"重启电脑后再删一次那个文件夹就行。",
                    UN_TITLE, MB_OK | MB_ICONWARNING | MB_TOPMOST);
    }

    // 自删：先试重启后删除，失败再交给 cmd
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    if (!MoveFileExW(self, nullptr, MOVEFILE_DELAY_UNTIL_REBOOT)) {
        std::wstring q = std::wstring(L"/c ping -n 3 127.0.0.1 >nul & del /f /q \"") + self + L"\"";
        STARTUPINFOW si;
        PROCESS_INFORMATION pi;
        ZeroMemory(&si, sizeof(si));
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        ZeroMemory(&pi, sizeof(pi));
        if (CreateProcessW(L"cmd.exe", (LPWSTR)q.c_str(), nullptr, nullptr, FALSE,
                           CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
            CloseHandle(pi.hProcess);
            CloseHandle(pi.hThread);
        }
    }
    return 0;
}

static BOOL CALLBACK FindAppProc(HWND h, LPARAM)
{
    wchar_t cls[64];
    if (GetClassNameW(h, cls, 64) && _wcsicmp(cls, L"LensHostWnd") == 0)
        PostMessageW(h, WM_CLOSE, 0, 0);
    return TRUE;
}

static bool KillApp(const std::wstring&)
{
    EnumWindows(FindAppProc, 0);

    // 再把主程序和完整性校验进程直接结束，否则文件删不掉
    auto killByName = [](const wchar_t* name) {
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snap == INVALID_HANDLE_VALUE) return;
        PROCESSENTRY32W pe; ZeroMemory(&pe, sizeof(pe));
        pe.dwSize = sizeof(pe);
        if (Process32FirstW(snap, &pe)) {
            do {
                if (_wcsicmp(pe.szExeFile, name) == 0) {
                    DWORD pid = pe.th32ProcessID;
                    if (pid == GetCurrentProcessId()) continue;
                    HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, pid);
                    if (h) { TerminateProcess(h, 0); CloseHandle(h); }
                }
            } while (Process32NextW(snap, &pe));
        }
        CloseHandle(snap);
    };
    killByName(L"文字放大镜.exe");
    killByName(L"完整性校验.exe");
    killByName(L"Guard.exe");
    return true;
}

static LRESULT CALLBACK UIProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_CREATE:
        Layout();
        return 0;
    case WM_MOUSEMOVE: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        int hit = 0;
        if (PtInRect(&rCancel, pt)) hit = 1;
        else if (PtInRect(&rRemove, pt)) hit = 2;
        if (hit != g_hover) {
            g_hover = hit;
            InvalidateRect(h, nullptr, FALSE);
        }
        TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, h, 0 };
        TrackMouseEvent(&tme);
        return 0;
    }
    case WM_MOUSELEAVE:
        if (g_hover) { g_hover = 0; InvalidateRect(h, nullptr, FALSE); }
        return 0;
    case WM_LBUTTONUP: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        if (PtInRect(&rCancel, pt)) { DestroyWindow(h); return 0; }
        if (PtInRect(&rRemove, pt)) { DoUninstall(); return 0; }
        return 0;
    }
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) DestroyWindow(h);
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
            PaintUI(mem, rc.right, rc.bottom);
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

int APIENTRY WinMain(HINSTANCE hInst, HINSTANCE, LPSTR, int)
{
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv && argc >= 3 && _wcsicmp(argv[1], L"--run") == 0) {
        std::wstring dir = argv[2];
        LocalFree(argv);
        return RunRemove(dir);
    }
    if (argv) LocalFree(argv);

    SetDpiAware();
    g_dpi = SystemDpi();

    GdiplusStartupInput gsi;
    if (GdiplusStartup(&g_gdip, &gsi, nullptr) != Ok) return 1;
    fTitle = new Font(L"Microsoft YaHei UI", SF(16.0f), FontStyleBold, UnitPixel);
    fBody  = new Font(L"Microsoft YaHei UI", SF(13.0f), FontStyleRegular, UnitPixel);
    fSmall = new Font(L"Microsoft YaHei UI", SF(11.5f), FontStyleRegular, UnitPixel);

    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_DROPSHADOW;
    wc.lpfnWndProc = UIProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON,
                                 GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0);
    wc.lpszClassName = L"ZLUninstallWnd";
    RegisterClassExW(&wc);

    int w = Px(400), h = Px(224);
    int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    g_hwnd = CreateWindowExW(WS_EX_TOPMOST, L"ZLUninstallWnd", UN_TITLE, WS_POPUP,
                             (sw - w) / 2, (sh - h) / 2, w, h,
                             nullptr, nullptr, hInst, nullptr);
    if (!g_hwnd) return 1;

    HRGN rgn = CreateRoundRectRgn(0, 0, w + 1, h + 1, Px(15), Px(15));
    SetWindowRgn(g_hwnd, rgn, TRUE);

    ShowWindow(g_hwnd, SW_SHOW);
    UpdateWindow(g_hwnd);
    SetForegroundWindow(g_hwnd);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    delete fTitle; delete fBody; delete fSmall;
    GdiplusShutdown(g_gdip);
    return 0;
}
