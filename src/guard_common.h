// 文字放大镜 · 完整性校验共享状态
// 校验程序把结果写进这块共享内存，主程序启动时只读其中两个 bit。
#pragma once
#include <windows.h>

#define ZL_SHM_NAME    L"Local\\ZoomLensGuardShm_v1"
#define ZL_MUTEX_NAME  L"Local\\ZoomLensGuardRun_v1"
#define ZLG_MAGIC      0x5A4C4731u   // 'ZLG1'

#define ZLG_BIT_OK      0x00000001u  // bit0：文件完整性校验通过
#define ZLG_BIT_REPAIR  0x00000002u  // bit1：目录里有可用的自动修复程序

#pragma pack(push, 1)
struct ZLGuardShm {
    DWORD   magic;      // ZLG_MAGIC
    DWORD   bits;       // 只用到低两位
    DWORD   pid;        // 校验进程 PID
    DWORD   stamp;      // 最近一次校验的 GetTickCount
    wchar_t ver[24];    // 校验程序版本
};
#pragma pack(pop)

// 读共享内存；成功返回 true（magic 对得上）
static inline bool ZlgReadShm(DWORD* bits, DWORD* pid)
{
    HANDLE m = OpenFileMappingW(FILE_MAP_READ, FALSE, ZL_SHM_NAME);
    if (!m) return false;
    bool ok = false;
    void* p = MapViewOfFile(m, FILE_MAP_READ, 0, 0, sizeof(ZLGuardShm));
    if (p) {
        const ZLGuardShm* s = (const ZLGuardShm*)p;
        if (s->magic == ZLG_MAGIC) {
            if (bits) *bits = s->bits;
            if (pid)  *pid  = s->pid;
            ok = true;
        }
        UnmapViewOfFile(p);
    }
    CloseHandle(m);
    return ok;
}

static inline bool ZlgProcAlive(DWORD pid)
{
    if (!pid) return false;
    HANDLE h = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return false;
    bool alive = WaitForSingleObject(h, 0) == WAIT_TIMEOUT;
    CloseHandle(h);
    return alive;
}

// 程序所在目录（带结尾反斜杠）
static inline void ZlgExeDir(wchar_t* out, size_t cch)
{
    GetModuleFileNameW(nullptr, out, (DWORD)cch);
    wchar_t* p = wcsrchr(out, L'\\');
    if (p) *(p + 1) = 0;
}
