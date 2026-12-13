# 文字放大镜 · ZoomLens

极简圆圈放大工具（Windows 10/11，C++ / Win32 / GDI+ / Magnification API）。

启动后屏幕上出现一个小圆圈，把圆圈拖到看不清的地方，圆圈里就把那一块放大显示。
不占地方、不停留在任务栏，关闭后缩到托盘。

## 版本

当前版本：**v0.9.0（测试版）**

## 使用

- **拖动**：按住圆圈内部拖动，圈心到哪就放大哪一片
- **缩放**：鼠标滚轮（在圆圈上），或 `Ctrl+Alt+加号 / 减号`
- **关闭**：点圆圈右上角的 `✕`，缩到托盘
- **打开**：点托盘图标
- **设置**：右键圆圈，或托盘右键 → 设置
- **显示 / 隐藏**：`Ctrl+Alt+M`
- **退出**：托盘右键 → 退出，或 `Ctrl+Alt+Q`

圆圈可以拖到屏幕边缘，但采样中心始终限制在屏幕范围内，边缘不会出现黑边。

## 特性

- 文字是原生放大（系统 Magnification API），不是截图放大，边界清晰
- 内存占用小，静止时几乎不占 CPU
- 设置面板：放大倍率 1.5×–6×、圆圈大小 160–460、开机自启动
- 启动自动检查更新，托盘菜单可手动检查
- 配置写在程序同目录的 `ZoomLens.ini`

## 构建

需要 MinGW-w64（g++ 支持 UCRT、静态链接）：

```powershell
cd res
windres app.rc -O coff -o app_res.o
g++ -O2 -s -mwindows ..\src\ZoomLens.cpp app_res.o -o ZoomLens.exe `
    -lurlmon -lwininet -lshcore -lgdiplus -lshell32 -luser32 -lgdi32 `
    -lole32 -lmsimg32 -ladvapi32 -static -static-libgcc -static-libstdc++
```

产物为单文件 `ZoomLens.exe`，无依赖。

## 自动更新

程序读取 `version.json` 里的版本号，与自身版本比较；有新版本时从
`https://github.com/1lbh1/ZoomLens/releases/latest/download/ZoomLens.exe` 下载，
由新版进程接管替换并重启。

## 许可

MIT
