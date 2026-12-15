// 文字放大镜 · 自动修复程序
// 从 GitHub 重新拉一份完整程序，覆盖掉损坏的文件，然后重新跑一次完整性校验。
#include <windows.h>
#include <windowsx.h>
#include <shlobj.h>
#include <string>
#include "guard_common.h"
#include "ui_mini.h"

#define REPAIR_VERSION L"1.1.6"
#define ZIP_URL  L"https://gh-proxy.com/https://github.com/1lbh1/ZoomLens/releases/download/v1.1.6/ZoomLens.zip"
#define VER_JSON_API L"https://api.github.com/repos/1lbh1/ZoomLens/contents/version.json"
#define VER_JSON_PROXY L"https://gh-proxy.com/https://raw.githubusercontent.com/1lbh1/ZoomLens/main/version.json"
#define VER_JSON_CDN L"https://cdn.jsdelivr.net/gh/1lbh1/ZoomLens@main/version.json"
#define VER_JSON_RAW L"https://raw.githubusercontent.com/1lbh1/ZoomLens/main/version.json"
#define WM_REPAIR_DONE (WM_APP + 7)

static HWND  g_hwnd = nullptr;
static HFONT g_font = nullptr;
static int   g_dpi = 96;
static int   g_hover = 0;         // 1=开始修复 2=关闭
static bool  g_busy = false;
static int   g_result = -1;       // 0 成功 1 下载失败 2 解压失败 3 复制失败 4 校验仍不过
static wchar_t g_status[256] = L"点击「开始修复」重新下载一份完整程序。";

static void SetStatus(const wchar_t* s)
{
    wcsncpy_s(g_status, s, _TRUNCATE);
    if (g_hwnd) InvalidateRect(g_hwnd, nullptr, FALSE);
}

static int  Px(int v) { return MulDiv(v, g_dpi, 96); }
static RECT rFix, rClose;

static void Layout()
{
    int w = Px(430), h = Px(226);
    rFix   = {w - Px(196), h - Px(52), w - Px(112), h - Px(16)};
    rClose = {w - Px(104), h - Px(52), w - Px(20),  h - Px(16)};
}

// ---------------------------------------------------------------- 业务

static bool CopyDir(const std::wstring& from, const std::wstring& to)
{
    WIN32_FIND_DATAW fd;
    std::wstring pat = from + L"\\*";
    HANDLE h = FindFirstFileW(pat.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return false;
    bool ok = true;
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        std::wstring src = from + L"\\" + fd.cFileName;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            std::wstring dst = to + L"\\" + fd.cFileName;
            CreateDirectoryW(dst.c_str(), nullptr);
            if (!CopyDir(src, dst)) ok = false;
            continue;
        }
        // 不动用户配置，也不覆盖正在运行的自己
        if (wcsstr(fd.cFileName, L".ini") || wcsstr(fd.cFileName, L"version.check.json")) continue;
        if (_wcsicmp(fd.cFileName, L"自动修复.exe") == 0) continue;
        if (!MoveFileExW(src.c_str(), (to + L"\\" + fd.cFileName).c_str(),
                         MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED)) ok = false;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return ok;
}

// 下载地址优先用 version.json 里的 zip_url：/releases/latest 对预发布版本不生效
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
static std::wstring ResolveZipUrl()
{
    wchar_t temp[MAX_PATH];
    GetTempPathW(MAX_PATH, temp);
    std::wstring jf = std::wstring(temp) + L"zl_ver.json";
    DeleteFileW(jf.c_str());
    const wchar_t* urls[5] = { VER_JSON_PROXY, VER_JSON_FAST, VER_JSON_CDN, VER_JSON_API, VER_JSON_RAW };
    char buf[8192] = {0};
    DWORD rd = 0;
    for (int i = 0; i < 5; ++i) {
        DeleteFileW(jf.c_str());
        if (URLDownloadToFileW(nullptr, urls[i], jf.c_str(), 0, nullptr) != S_OK) continue;
        HANDLE f = CreateFileW(jf.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        if (f == INVALID_HANDLE_VALUE) continue;
        ZeroMemory(buf, sizeof(buf)); rd = 0;
        ReadFile(f, buf, sizeof(buf) - 1, &rd, nullptr);
        CloseHandle(f);
        if (rd > 0 && (strstr(buf, "zip_url") || strstr(buf, "\"encoding\""))) break;
        ZeroMemory(buf, sizeof(buf)); rd = 0;
    }
    DeleteFileW(jf.c_str());
    if (rd == 0) return ZIP_URL;

std::string s(buf);
    if (s.find("\"encoding\"") != std::string::npos) {
        const std::string ck = "\"content\":\"";
        size_t cp = s.find(ck);
        if (cp != std::string::npos) {
            cp += ck.size();
            size_t ce = s.find(0x22, cp);
            if (ce != std::string::npos) { std::string d = B64Dec(s.substr(cp, ce - cp)); if (!d.empty()) s = d; }
        }
    }
    const std::string key = "\"zip_url\":\"";
    size_t i = s.find(key);
    if (i == std::string::npos) return ZIP_URL;
    i += key.size();
    size_t j = s.find('"', i);
    if (j == std::string::npos) return ZIP_URL;
    std::string url = s.substr(i, j - i);
    if (url.rfind("https://github.com/1lbh1/ZoomLens/releases/download/", 0) != 0 &&
        url.rfind("https://cdn.jsdelivr.net/gh/1lbh1/ZoomLens@", 0) != 0 &&
        url.rfind("https://gh-proxy.com/https://github.com/1lbh1/ZoomLens/releases/download/", 0) != 0) return ZIP_URL;
    wchar_t wu[512] = L"";
    MultiByteToWideChar(CP_UTF8, 0, url.c_str(), -1, wu, 512);
    return wu;
}
static DWORD WINAPI RepairWorker(LPVOID)
{
    wchar_t dir[MAX_PATH];
    ZlgExeDir(dir, MAX_PATH);

    wchar_t temp[MAX_PATH];
    GetTempPathW(MAX_PATH, temp);
    std::wstring zip    = std::wstring(temp) + L"zl_repair.zip";
    std::wstring unpack = std::wstring(temp) + L"zl_repair_dir";

    SetStatus(L"正在下载完整程序…");
    DeleteFileW(zip.c_str());
    std::wstring url = ResolveZipUrl();
    HRESULT hr = URLDownloadToFileW(nullptr, url.c_str(), zip.c_str(), 0, nullptr);
    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (hr != S_OK || !GetFileAttributesExW(zip.c_str(), GetFileExInfoStandard, &fad) ||
        fad.nFileSizeLow < 50000) {
        g_result = 1;
        PostMessageW(g_hwnd, WM_REPAIR_DONE, 0, 0);
        return 0;
    }

    SetStatus(L"正在解压…");
    std::wstring cmd = L"tar.exe -xf \"" + zip + L"\" -C \"" + unpack + L"\"";
    CreateDirectoryW(unpack.c_str(), nullptr);
    STARTUPINFOW si; ZeroMemory(&si, sizeof(si)); si.cb = sizeof(si);
    PROCESS_INFORMATION pi; ZeroMemory(&pi, sizeof(pi));
    std::wstring c = cmd;
    if (CreateProcessW(nullptr, (LPWSTR)c.c_str(), nullptr, nullptr, FALSE,
                       CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        WaitForSingleObject(pi.hProcess, 60000);
        CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
    }

    SetStatus(L"正在覆盖文件…");
    if (!CopyDir(unpack, dir)) {
        g_result = 3;
        PostMessageW(g_hwnd, WM_REPAIR_DONE, 0, 0);
        return 0;
    }

    SetStatus(L"正在重新校验…");
    std::wstring guard = std::wstring(dir) + L"完整性校验.exe";
    PROCESS_INFORMATION gp; ZeroMemory(&gp, sizeof(gp));
    std::wstring gc = L"\"" + guard + L"\" --once";
    STARTUPINFOW gsi; ZeroMemory(&gsi, sizeof(gsi)); gsi.cb = sizeof(gsi);
    if (CreateProcessW(guard.c_str(), (LPWSTR)gc.c_str(), nullptr, nullptr, FALSE,
                       CREATE_NO_WINDOW, nullptr, dir, &gsi, &gp)) {
        WaitForSingleObject(gp.hProcess, 30000);
        CloseHandle(gp.hProcess); CloseHandle(gp.hThread);
    }

    DWORD bits = 0, pid = 0;
    bool pass = ZlgReadShm(&bits, &pid) && (bits & ZLG_BIT_OK);
    g_result = pass ? 0 : 4;
    PostMessageW(g_hwnd, WM_REPAIR_DONE, 0, 0);
    return 0;
}

// ---------------------------------------------------------------- 窗口

static LRESULT CALLBACK RepairProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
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

        Font title(L"Microsoft YaHei UI", UiS(15, g_dpi), FontStyleBold, UnitPixel);
        Font body(L"Microsoft YaHei UI", UiS(12.5f, g_dpi), FontStyleRegular, UnitPixel);
        Font small(L"Microsoft YaHei UI", UiS(11, g_dpi), FontStyleRegular, UnitPixel);

        UiText(g, L"自动修复", &title, Color(255, 240, 245, 252),
               UiS(22, g_dpi), UiS(14, g_dpi), UiS(200, g_dpi), UiS(26, g_dpi));
        UiText(g, L"重新下载一份完整程序，覆盖掉损坏或被改过的文件",
               &small, Color(255, 122, 132, 150),
               UiS(22, g_dpi), UiS(40, g_dpi), UiS(380, g_dpi), UiS(20, g_dpi));
        UiText(g, g_status, &body, Color(255, 196, 206, 220),
               UiS(22, g_dpi), UiS(86, g_dpi), UiS(386, g_dpi), UiS(58, g_dpi), StringAlignmentNear, true);
        UiText(g, L"v" REPAIR_VERSION L" 测试版", &small, Color(255, 108, 116, 132),
               UiS(22, g_dpi), (REAL)(c.h - Px(46)), UiS(150, g_dpi), UiS(30, g_dpi));

        UiButton(g, rFix, g_busy ? L"修复中…" : L"开始修复", &body, true, g_hover == 1, g_dpi);
        UiButton(g, rClose, L"关闭", &body, false, g_hover == 2, g_dpi);
        UiPaintEnd(c);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_MOUSEMOVE: {
        POINT pt = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        int hv = PtInRect(&rFix, pt) ? 1 : (PtInRect(&rClose, pt) ? 2 : 0);
        if (hv != g_hover) {
            g_hover = hv;
            if (!g_busy) InvalidateRect(hwnd, nullptr, FALSE);
        }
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
        if (PtInRect(&rFix, pt)) {
            g_busy = true;
            SetStatus(L"准备中…");
            CreateThread(nullptr, 0, RepairWorker, nullptr, 0, nullptr);
        } else if (PtInRect(&rClose, pt)) {
            DestroyWindow(hwnd);
        }
        return 0;
    }
    case WM_REPAIR_DONE:
        g_busy = false;
        if (g_result == 0) {
            SetStatus(L"修复完成，文件完整性校验通过。可以重新打开《文字放大镜》了。");
        } else if (g_result == 1) {
            SetStatus(L"下载失败：连不上 GitHub。请检查网络后重试，或到 Releases 页面手动下载。");
        } else if (g_result == 3) {
            SetStatus(L"复制文件失败：请先退出《文字放大镜》再重新修复。");
        } else if (g_result == 4) {
            SetStatus(L"文件已覆盖，但完整性校验仍不通过。请到 Releases 页面手动下载完整压缩包。");
        } else {
            SetStatus(L"解压失败：可能是下载的文件不完整，请重试。");
        }
        InvalidateRect(hwnd, nullptr, FALSE);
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

    GdiplusStartupInput gsi; ULONG_PTR tok;
    if (GdiplusStartup(&tok, &gsi, nullptr) != Ok) return 1;

    {
        HDC dc = GetDC(nullptr);
        g_dpi = GetDeviceCaps(dc, LOGPIXELSX);
        ReleaseDC(nullptr, dc);
    }

    WNDCLASSEXW wc; ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_DROPSHADOW;
    wc.lpfnWndProc = RepairProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    wc.hIcon = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON, 32, 32, 0);
    wc.hIconSm = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON, 16, 16, 0);
    wc.lpszClassName = L"ZLRepairWnd";
    RegisterClassExW(&wc);

    g_hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_COMPOSITED, L"ZLRepairWnd", L"自动修复", WS_POPUP,
                             0, 0, Px(430), Px(226), nullptr, nullptr, hInst, nullptr);
    if (!g_hwnd) return 1;

    RECT wa; SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    SetWindowPos(g_hwnd, nullptr, wa.left + (wa.right - wa.left - Px(430)) / 2,
                 wa.top + (wa.bottom - wa.top - Px(226)) / 2, 0, 0,
                 SWP_NOSIZE | SWP_NOZORDER);
    HRGN rgn = CreateRoundRectRgn(0, 0, Px(430) + 1, Px(226) + 1, Px(16), Px(16));
    SetWindowRgn(g_hwnd, rgn, TRUE);

    ShowWindow(g_hwnd, SW_SHOW);
    UpdateWindow(g_hwnd);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    GdiplusShutdown(tok);
    return 0;
}
