// 文字放大镜 · 安装程序
// 自带压缩包（资源 RCDATA 12），装好文件、写卸载信息、加到开机启动、建快捷方式。
#include <windows.h>
#include <windowsx.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <string>
#include <cstdarg>
#include "ui_mini.h"

#define SETUP_VERSION L"1.1.0"
#define IDR_PAYLOAD   12
#define WM_STEP_DONE  (WM_APP + 9)

static HWND  g_hwnd = nullptr;
static int   g_dpi = 96;
static int   g_hover = 0;     // 1=安装 2=取消 3=浏览
static bool  g_busy = false;
static wchar_t g_dir[MAX_PATH] = L"";
static wchar_t g_status[256] = L"点「安装」开始，会自动装好并添加开机自启。";
static int   g_result = -1;

static bool g_silent = false;   // --silent：不显示界面直接装完退出（也用于自动化测试）

static void Log(const wchar_t* fmt, ...)
{
    if (!g_silent) return;
    wchar_t tmp[MAX_PATH]; GetTempPathW(MAX_PATH, tmp);
    std::wstring p = std::wstring(tmp) + L"zl_setup.log";
    FILE* f = nullptr;
    if (_wfopen_s(&f, p.c_str(), L"a, ccs=UTF-8") != 0 || !f) return;
    va_list ap; va_start(ap, fmt);
    vfwprintf(f, fmt, ap);
    va_end(ap);
    fwprintf(f, L"\n");
    fclose(f);
}
static int Px(int v) { return MulDiv(v, g_dpi, 96); }
static RECT rInstall, rCancel, rBrowse;

static void Layout()
{
    int w = Px(470), h = Px(250);
    rInstall = {w - Px(196), h - Px(52), w - Px(112), h - Px(16)};
    rCancel  = {w - Px(104), h - Px(52), w - Px(20),  h - Px(16)};
    rBrowse  = {w - Px(78),  Px(104),       w - Px(22), Px(130)};
}

static void PickDir()
{
    BROWSEINFOW bi; ZeroMemory(&bi, sizeof(bi));
    bi.lpszTitle = L"选择安装位置";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    LPITEMIDLIST id = SHBrowseForFolderW(&bi);
    if (!id) return;
    wchar_t path[MAX_PATH] = L"";
    if (SHGetPathFromIDListW(id, path)) {
        if (path[0] && path[wcslen(path) - 1] != L'\\') wcscat_s(path, L"\\");
        wcscpy_s(g_dir, path);
        InvalidateRect(g_hwnd, nullptr, FALSE);
    }
    CoTaskMemFree(id);
}

// ---------------------------------------------------------------- 安装

static bool ExtractPayload(const std::wstring& zipOut, const std::wstring& dirOut)
{
    Log(L"extract: start %s", zipOut.c_str());
    HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(IDR_PAYLOAD), MAKEINTRESOURCEW(10));
    if (!res) { Log(L"extract: no res"); return false; }
    HGLOBAL gl = LoadResource(nullptr, res);
    void* p = LockResource(gl);
    DWORD sz = SizeofResource(nullptr, res);
    if (!p || sz < 1024) { Log(L"extract: bad res %u", sz); return false; }
    Log(L"extract: res size %u", sz);

    HANDLE f = CreateFileW(zipOut.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD wrote = 0;
    BOOL ok = WriteFile(f, p, sz, &wrote, nullptr);
    CloseHandle(f);
    if (!ok || wrote != sz) return false;

    CreateDirectoryW(dirOut.c_str(), nullptr);
    std::wstring cmd = L"tar.exe -xf \"" + zipOut + L"\" -C \"" + dirOut + L"\"";
    STARTUPINFOW si; ZeroMemory(&si, sizeof(si)); si.cb = sizeof(si);
    PROCESS_INFORMATION pi; ZeroMemory(&pi, sizeof(pi));
    std::wstring c = cmd;
    bool ran = CreateProcessW(nullptr, (LPWSTR)c.c_str(), nullptr, nullptr, FALSE,
                              CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi) != FALSE;
    if (ran) {
        WaitForSingleObject(pi.hProcess, 90000);
        CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
    }
    return ran;
}

static bool CopyTree(const std::wstring& from, const std::wstring& to)
{
    WIN32_FIND_DATAW fd;
    std::wstring pat = from + L"\\*";
    HANDLE h = FindFirstFileW(pat.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return false;
    bool ok = true;
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        std::wstring src = from + L"\\" + fd.cFileName;
        std::wstring dst = to + fd.cFileName;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            CreateDirectoryW(dst.c_str(), nullptr);
            if (!CopyTree(src, dst)) ok = false;
            continue;
        }
        if (!CopyFileW(src.c_str(), dst.c_str(), FALSE)) ok = false;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return ok;
}

static void SetRegStr(HKEY root, const wchar_t* sub, const wchar_t* name, const std::wstring& val)
{
    HKEY k = nullptr;
    if (RegCreateKeyExW(root, sub, 0, nullptr, 0, KEY_WRITE, nullptr, &k, nullptr) != ERROR_SUCCESS) return;
    RegSetValueExW(k, name, 0, REG_SZ, (const BYTE*)val.c_str(),
                   (DWORD)((val.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(k);
}

static void SetRegNum(HKEY root, const wchar_t* sub, const wchar_t* name, DWORD v)
{
    HKEY k = nullptr;
    if (RegCreateKeyExW(root, sub, 0, nullptr, 0, KEY_WRITE, nullptr, &k, nullptr) != ERROR_SUCCESS) return;
    RegSetValueExW(k, name, 0, REG_DWORD, (const BYTE*)&v, sizeof(v));
    RegCloseKey(k);
}

static void MakeShortcut(const std::wstring& lnk, const std::wstring& target,
                         const std::wstring& workdir, const wchar_t* desc)
{
    IShellLinkW* sl = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                               IID_IShellLinkW, (void**)&sl))) return;
    sl->SetPath(target.c_str());
    sl->SetWorkingDirectory(workdir.c_str());
    sl->SetDescription(desc);
    IPersistFile* pf = nullptr;
    if (SUCCEEDED(sl->QueryInterface(IID_IPersistFile, (void**)&pf))) {
        pf->Save(lnk.c_str(), TRUE);
        pf->Release();
    }
    sl->Release();
}

static DWORD WINAPI InstallWorker(LPVOID)
{
    Log(L"worker: start dir=%s", g_dir);
    std::wstring dir = g_dir;
    if (dir.empty() || dir[dir.size() - 1] != L'\\') dir += L"\\";

    wchar_t temp[MAX_PATH];
    GetTempPathW(MAX_PATH, temp);
    std::wstring zip = std::wstring(temp) + L"zl_setup_payload.zip";
    std::wstring out = std::wstring(temp) + L"zl_setup_payload";

    if (!ExtractPayload(zip, out)) { Log(L"worker: extract failed"); g_result = 1; PostMessageW(g_hwnd, WM_STEP_DONE, 0, 0); return 0; }
    CreateDirectoryW(dir.c_str(), nullptr);

    bool copied = CopyTree(out, dir);
    Log(L"worker: copied=%d", (int)copied);
    if (!copied) { g_result = 2; PostMessageW(g_hwnd, WM_STEP_DONE, 0, 0); return 0; }

    // 卸载信息
    const wchar_t* unkey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\ZoomLens";
    SetRegStr(HKEY_CURRENT_USER, unkey, L"DisplayName", L"文字放大镜");
    SetRegStr(HKEY_CURRENT_USER, unkey, L"DisplayVersion", SETUP_VERSION);
    SetRegStr(HKEY_CURRENT_USER, unkey, L"Publisher", L"1lbh1");
    SetRegStr(HKEY_CURRENT_USER, unkey, L"InstallLocation", dir);
    SetRegStr(HKEY_CURRENT_USER, unkey, L"DisplayIcon", dir + L"文字放大镜.exe");
    SetRegStr(HKEY_CURRENT_USER, unkey, L"UninstallString", L"\"" + dir + L"卸载程序.exe\"");
    SetRegNum(HKEY_CURRENT_USER, unkey, L"NoModify", 1);
    SetRegNum(HKEY_CURRENT_USER, unkey, L"NoRepair", 1);

    // 开机启动：启动的是完整性校验程序
    SetRegStr(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
              L"文字放大镜完整性校验", L"\"" + dir + L"完整性校验.exe\"");

    // 快捷方式
    wchar_t desk[MAX_PATH] = L"", prog[MAX_PATH] = L"";
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_DESKTOPDIRECTORY, nullptr, 0, desk)))
        MakeShortcut(std::wstring(desk) + L"\\文字放大镜.lnk", dir + L"文字放大镜.exe", dir, L"极简圆圈放大镜");
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_PROGRAMS, nullptr, 0, prog))) {
        std::wstring sub = std::wstring(prog) + L"\\文字放大镜";
        CreateDirectoryW(sub.c_str(), nullptr);
        MakeShortcut(sub + L"\\文字放大镜.lnk", dir + L"文字放大镜.exe", dir, L"极简圆圈放大镜");
        MakeShortcut(sub + L"\\卸载文字放大镜.lnk", dir + L"卸载程序.exe", dir, L"卸载文字放大镜");
    }

    // 先让校验程序跑一次，把结果写进共享内存
    std::wstring guard = dir + L"完整性校验.exe";
    if (GetFileAttributesW(guard.c_str()) != INVALID_FILE_ATTRIBUTES) {
        STARTUPINFOW si2; ZeroMemory(&si2, sizeof(si2)); si2.cb = sizeof(si2);
        PROCESS_INFORMATION pi2; ZeroMemory(&pi2, sizeof(pi2));
        std::wstring c = L"\"" + guard + L"\" --once";
        if (CreateProcessW(guard.c_str(), (LPWSTR)c.c_str(), nullptr, nullptr, FALSE,
                           CREATE_NO_WINDOW, nullptr, dir.c_str(), &si2, &pi2)) {
            WaitForSingleObject(pi2.hProcess, 20000);
            CloseHandle(pi2.hProcess); CloseHandle(pi2.hThread);
        }
        // 常驻实例
        if (!g_silent) {
            std::wstring c2 = L"\"" + guard + L"\"";
            if (CreateProcessW(guard.c_str(), (LPWSTR)c2.c_str(), nullptr, nullptr, FALSE,
                               CREATE_NO_WINDOW, nullptr, dir.c_str(), &si2, &pi2)) {
                CloseHandle(pi2.hProcess); CloseHandle(pi2.hThread);
            }
        }
    }

    // 打开主程序
    std::wstring app = dir + L"文字放大镜.exe";
    if (!g_silent && GetFileAttributesW(app.c_str()) != INVALID_FILE_ATTRIBUTES) {
        ShellExecuteW(nullptr, L"open", app.c_str(), nullptr, dir.c_str(), SW_SHOWNORMAL);
    }

    Log(L"worker: done ok");
    g_result = 0;
    PostMessageW(g_hwnd, WM_STEP_DONE, 0, 0);
    return 0;
}

// ---------------------------------------------------------------- 窗口

static LRESULT CALLBACK SetupProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE:
        Layout();
        UiRoundWindow(hwnd, g_dpi, 14.0f);
        return 0;
    case WM_PAINT: {
        UiCanvas c; UiPaintStart(c, hwnd);
        Graphics& g = *c.g;
        UiCard(g, (REAL)c.w, (REAL)c.h, UiS(14, g_dpi));

        Font title(L"Microsoft YaHei UI", UiS(16, g_dpi), FontStyleBold, UnitPixel);
        Font body(L"Microsoft YaHei UI", UiS(12.5f, g_dpi), FontStyleRegular, UnitPixel);
        Font small(L"Microsoft YaHei UI", UiS(11, g_dpi), FontStyleRegular, UnitPixel);

        UiText(g, L"文字放大镜 · 安装程序", &title, Color(255, 240, 245, 252),
               UiS(24, g_dpi), UiS(16, g_dpi), UiS(300, g_dpi), UiS(26, g_dpi));
        UiText(g, L"v" SETUP_VERSION L" 测试版 · 动态链接版", &small, Color(255, 122, 132, 150),
               UiS(24, g_dpi), UiS(42, g_dpi), UiS(320, g_dpi), UiS(20, g_dpi));

        UiText(g, L"安装到", &small, Color(255, 150, 160, 178),
               UiS(24, g_dpi), UiS(76, g_dpi), UiS(60, g_dpi), UiS(24, g_dpi));
        UiText(g, g_dir, &body, Color(255, 210, 220, 234),
               UiS(24, g_dpi), UiS(104, g_dpi), UiS(320, g_dpi), UiS(26, g_dpi));

        UiText(g, g_status, &body, Color(255, 176, 188, 204),
               UiS(24, g_dpi), UiS(150, g_dpi), UiS(420, g_dpi), UiS(48, g_dpi), StringAlignmentNear, true);

        UiButton(g, rBrowse, L"浏览", &body, false, g_hover == 3, g_dpi);
        UiButton(g, rInstall, g_busy ? L"安装中…" : L"安装", &body, true, g_hover == 1, g_dpi);
        UiButton(g, rCancel, g_busy ? L"请稍等" : L"取消", &body, false, g_hover == 2, g_dpi);
        UiPaintEnd(c);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_MOUSEMOVE: {
        POINT pt = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        int hv = PtInRect(&rInstall, pt) ? 1 : (PtInRect(&rCancel, pt) ? 2 : (PtInRect(&rBrowse, pt) ? 3 : 0));
        if (hv != g_hover) { g_hover = hv; if (!g_busy) InvalidateRect(hwnd, nullptr, FALSE); }
        TRACKMOUSEEVENT tme = {sizeof(tme), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&tme);
        return 0;
    }
    case WM_MOUSELEAVE:
        if (g_hover) { g_hover = 0; InvalidateRect(hwnd, nullptr, FALSE); }
        return 0;
    case WM_LBUTTONUP: {
        if (g_busy) return 0;
        POINT pt = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        Log(L"click at %d,%d install=%d cancel=%d", (int)pt.x, (int)pt.y, (int)PtInRect(&rInstall, pt), (int)PtInRect(&rCancel, pt));
        if (PtInRect(&rBrowse, pt)) {
            PickDir();
        } else if (PtInRect(&rInstall, pt)) {
            g_busy = true;
            wcsncpy_s(g_status, L"正在安装，请稍等…", _TRUNCATE);
            InvalidateRect(hwnd, nullptr, FALSE);
            CreateThread(nullptr, 0, InstallWorker, nullptr, 0, nullptr);
        } else if (PtInRect(&rCancel, pt)) {
            DestroyWindow(hwnd);
        }
        return 0;
    }
    case WM_STEP_DONE:
        g_busy = false;
        if (g_result == 0) {
            wcsncpy_s(g_status, L"安装完成，已添加到开机启动，并打开《文字放大镜》。", _TRUNCATE);
            InvalidateRect(hwnd, nullptr, FALSE);
            SetTimer(hwnd, 1, 1600, nullptr);
        } else if (g_result == 1) {
            wcsncpy_s(g_status, L"解压安装包失败：文件可能被占用，关掉杀毒软件再试一次。", _TRUNCATE);
        } else {
            wcsncpy_s(g_status, L"复制文件失败：请换一个安装目录，或先关掉正在运行的旧版本。", _TRUNCATE);
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_TIMER:
        KillTimer(hwnd, 1);
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE, LPSTR, int)
{
    { typedef BOOL (WINAPI *PFN)(HANDLE); HMODULE u = GetModuleHandleW(L"user32.dll"); PFN f = (PFN)GetProcAddress(u, "SetProcessDpiAwarenessContext"); if (f) f((HANDLE)-4); }
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    GdiplusStartupInput gsi; ULONG_PTR tok;
    if (GdiplusStartup(&tok, &gsi, nullptr) != Ok) return 1;

    {
        HDC dc = GetDC(nullptr);
        g_dpi = GetDeviceCaps(dc, LOGPIXELSX);
        ReleaseDC(nullptr, dc);
    }

    // 默认装到 D:\文字放大镜（有 D 盘时），否则装到 LocalAppData
    if (GetFileAttributesW(L"D:\\") != INVALID_FILE_ATTRIBUTES) {
        wcscpy_s(g_dir, L"D:\\文字放大镜\\");
    } else {
        wchar_t appdata[MAX_PATH] = L"";
        if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, appdata))) {
            wcscpy_s(g_dir, appdata);
            wcscat_s(g_dir, L"\\ZoomLens\\");
        } else {
            wcscpy_s(g_dir, L"C:\\ZoomLens\\");
        }
    }

    if (wcsstr(GetCommandLineW(), L"--silent")) {
        g_silent = true;
        InstallWorker(nullptr);
        return (int)g_result;
    }

    WNDCLASSEXW wc; ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_DROPSHADOW;
    wc.lpfnWndProc = SetupProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    wc.hIcon = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON, 32, 32, 0);
    wc.hIconSm = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON, 16, 16, 0);
    wc.lpszClassName = L"ZLSetupWnd";
    RegisterClassExW(&wc);

    g_hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_COMPOSITED, L"ZLSetupWnd", L"文字放大镜 安装程序", WS_POPUP,
                             0, 0, Px(470), Px(250), nullptr, nullptr, hInst, nullptr);
    if (!g_hwnd) return 1;

    RECT wa; SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    SetWindowPos(g_hwnd, nullptr, wa.left + (wa.right - wa.left - Px(470)) / 2,
                 wa.top + (wa.bottom - wa.top - Px(250)) / 2, 0, 0,
                 SWP_NOSIZE | SWP_NOZORDER);
    HRGN rgn = CreateRoundRectRgn(0, 0, Px(470) + 1, Px(250) + 1, Px(16), Px(16));
    SetWindowRgn(g_hwnd, rgn, TRUE);

    ShowWindow(g_hwnd, SW_SHOW);
    UpdateWindow(g_hwnd);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    GdiplusShutdown(tok);
    CoUninitialize();
    return 0;
}
