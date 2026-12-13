# 一键构建（MinGW-w64 / g++）
# 用法：pwsh -File build.ps1
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$res  = Join-Path $root "res"
$out  = Join-Path $root "ZoomLens.exe"

Push-Location $res
& windres app.rc -O coff -o app_res.o
Pop-Location

& g++ -O2 -s -mwindows (Join-Path $root "src\ZoomLens.cpp") (Join-Path $res "app_res.o") `
    -o $out `
    -lurlmon -lwininet -lshcore -lgdiplus -lshell32 -luser32 -lgdi32 `
    -lole32 -lmsimg32 -ladvapi32 -static -static-libgcc -static-libstdc++

Remove-Item (Join-Path $res "app_res.o") -ErrorAction SilentlyContinue
Write-Host "built: $out"
