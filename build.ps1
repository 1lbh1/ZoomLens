# 一键构建（MinGW-w64 / g++，动态链接运行库）
# 用法：pwsh -File build.ps1
# 产物：dist\文字放大镜.exe + dist\卸载程序.exe + 三个运行库 DLL
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$res  = Join-Path $root "res"
$dist = Join-Path $root "dist"
$mingw = Split-Path -Parent ((Get-Command g++).Source)

New-Item -ItemType Directory -Force -Path $dist | Out-Null

Push-Location $res
& windres app.rc -O coff -o app_res.o
& windres uninst.rc -O coff -o uninst_res.o
Pop-Location

$flags = @("-O2", "-s", "-mwindows")
$libs  = @("-lurlmon", "-lwininet", "-lshcore", "-lgdiplus", "-lshell32",
           "-luser32", "-lgdi32", "-lole32", "-lmsimg32", "-ladvapi32")

& g++ @flags (Join-Path $root "src\ZoomLens.cpp") (Join-Path $res "app_res.o") `
    -o (Join-Path $dist "文字放大镜.exe") @libs

& g++ @flags (Join-Path $root "src\Uninstall.cpp") (Join-Path $res "uninst_res.o") `
    -o (Join-Path $dist "卸载程序.exe") @libs

Remove-Item (Join-Path $res "app_res.o") -ErrorAction SilentlyContinue
Remove-Item (Join-Path $res "uninst_res.o") -ErrorAction SilentlyContinue

foreach ($dll in @("libgcc_s_seh-1.dll", "libstdc++-6.dll", "libwinpthread-1.dll")) {
    $src = Join-Path $mingw $dll
    if (Test-Path $src) { Copy-Item $src $dist -Force } else { Write-Warning "缺少 $dll" }
}

Get-ChildItem $dist | Select-Object Name, Length | Format-Table -AutoSize
Write-Host "built -> $dist"
