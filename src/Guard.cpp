// 文字放大镜 · 完整性校验程序（Guard）
// 开机自启：启动后校验目录里的文件，把结果写进共享内存的两个 bit，然后常驻并把内存压到最小。
#include <windows.h>
#include <psapi.h>
#include <stdio.h>
#include <string>
#include "guard_common.h"
#include "sha256.h"

#define GUARD_VERSION L"1.1.0"
#define TIMER_CHECK   1
#define CHECK_INTERVAL_MS 4000

static HWND  g_hwnd = nullptr;
static HANDLE g_shm = nullptr;
static ZLGuardShm* g_view = nullptr;
static DWORD g_bits = 0;

// ---------------------------------------------------------------- 清单

static bool ReadManifest(std::wstring& text)
{
    wchar_t dir[MAX_PATH];
    ZlgExeDir(dir, MAX_PATH);
    std::wstring path = std::wstring(dir) + L"guard.manifest";
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") != 0 || !f) return false;
    char buf[8192];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    buf[n] = 0;
    fclose(f);
    wchar_t wbuf[8192] = L"";
    MultiByteToWideChar(CP_UTF8, 0, buf, -1, wbuf, 8192);
    text = wbuf;
    return !text.empty();
}

// 清单每行：<64 位 sha256> 空格 <文件名>
static bool VerifyAll(int* okCount, int* badCount)
{
    std::wstring text;
    *okCount = 0; *badCount = 0;
    if (!ReadManifest(text)) return false;

    wchar_t dir[MAX_PATH];
    ZlgExeDir(dir, MAX_PATH);

    size_t pos = 0;
    bool allOk = true;
    while (pos < text.size()) {
        size_t eol = text.find(L'\n', pos);
        if (eol == std::wstring::npos) eol = text.size();
        std::wstring line = text.substr(pos, eol - pos);
        pos = eol + 1;
        while (!line.empty() && (line.back() == L'\r' || line.back() == L' ')) line.pop_back();
        if (line.size() < 66) continue;
        std::wstring hash = line.substr(0, 64);
        size_t sp = line.find_first_not_of(L' ', 64);
        if (sp == std::wstring::npos) continue;
        std::wstring name = line.substr(sp);

        std::wstring full = std::wstring(dir) + name;
        wchar_t got[65] = L"";
        if (!zl_sha::FileHex(full.c_str(), got)) { ++*badCount; allOk = false; continue; }
        if (_wcsicmp(got, hash.c_str()) == 0) ++*okCount; else { ++*badCount; allOk = false; }
    }
    if (*okCount == 0) allOk = false;
    return allOk;
}

static bool RepairExists()
{
    wchar_t dir[MAX_PATH];
    ZlgExeDir(dir, MAX_PATH);
    std::wstring a = std::wstring(dir) + L"自动修复.exe";
    if (GetFileAttributesW(a.c_str()) != INVALID_FILE_ATTRIBUTES) return true;
    std::wstring b = std::wstring(dir) + L"Repair.exe";
    return GetFileAttributesW(b.c_str()) != INVALID_FILE_ATTRIBUTES;
}

// ---------------------------------------------------------------- 共享内存

static bool OpenShm(bool create)
{
    if (create) {
        g_shm = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                   sizeof(ZLGuardShm), ZL_SHM_NAME);
    } else {
        g_shm = OpenFileMappingW(FILE_MAP_WRITE, FALSE, ZL_SHM_NAME);
    }
    if (!g_shm) return false;
    g_view = (ZLGuardShm*)MapViewOfFile(g_shm, FILE_MAP_WRITE, 0, 0, sizeof(ZLGuardShm));
    return g_view != nullptr;
}

static void Publish()
{
    if (g_view) {
        g_view->pid   = GetCurrentProcessId();
        g_view->stamp = GetTickCount();
        wcsncpy_s(g_view->ver, GUARD_VERSION, _TRUNCATE);
        InterlockedExchange((volatile LONG*)&g_view->bits, (LONG)g_bits);
        g_view->magic = ZLG_MAGIC;   // magic 最后写，避免主程序读到半成品
    }
    HANDLE m = CreateMutexW(nullptr, FALSE, ZL_MUTEX_NAME);
    if (m) CloseHandle(m);
}

// 把工作集压到最小：进程常驻但几乎不占内存
static void TrimMemory()
{
    SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
    EmptyWorkingSet(GetCurrentProcess());
}

static void RunCheck()
{
    int ok = 0, bad = 0;
    bool pass = VerifyAll(&ok, &bad);
    DWORD bits = 0;
    if (pass) bits |= ZLG_BIT_OK;
    if (RepairExists()) bits |= ZLG_BIT_REPAIR;
    g_bits = bits;
    Publish();
    TrimMemory();
}

// ---------------------------------------------------------------- 窗口

static LRESULT CALLBACK GuardProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM)
{
    switch (msg) {
    case WM_TIMER:
        if (wp == TIMER_CHECK) RunCheck();
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, 0);
}

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE, LPSTR, int)
{
    // 单实例：已经有一个在跑，就让它继续写共享内存
    HANDLE once = CreateMutexW(nullptr, TRUE, L"Local\\ZoomLensGuardOnce_v1");
    if (once && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(once);
        return 0;
    }

    bool onceMode = wcsstr(GetCommandLineW(), L"--once") != nullptr;

    if (!OpenShm(true)) return 1;
    RunCheck();

    if (onceMode) {
        if (g_view) UnmapViewOfFile(g_view);
        if (g_shm) CloseHandle(g_shm);
        if (once) CloseHandle(once);
        return 0;
    }

    WNDCLASSEXW wc; ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = GuardProc;
    wc.hInstance = hInst;
    wc.lpszClassName = L"ZLGuardWnd";
    RegisterClassExW(&wc);

    // 消息专用窗口：不出现在任务栏 / 桌面上
    g_hwnd = CreateWindowExW(0, L"ZLGuardWnd", L"", 0, 0, 0, 0, 0,
                             HWND_MESSAGE, nullptr, hInst, nullptr);
    if (!g_hwnd) return 1;

    SetTimer(g_hwnd, TIMER_CHECK, CHECK_INTERVAL_MS, nullptr);
    TrimMemory();

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    KillTimer(g_hwnd, TIMER_CHECK);
    if (g_view) { g_view->magic = 0; UnmapViewOfFile(g_view); }
    if (g_shm) CloseHandle(g_shm);
    if (once) CloseHandle(once);
    return 0;
}
