# 一键构建（MinGW-w64 / g++，动态链接运行库）
# 用法：pwsh -File build.ps1
# 产物：dist\文字放大镜.exe、完整性校验.exe、自动修复.exe、卸载程序.exe、安装程序.exe + 三个运行库 DLL
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$res  = Join-Path $root "res"
$dist = Join-Path $root "dist"
$mingw = Split-Path -Parent ((Get-Command g++).Source)

New-Item -ItemType Directory -Force -Path $dist | Out-Null

$flags = @("-O2", "-s", "-mwindows")
$libs  = @("-lurlmon", "-lwininet", "-lshcore", "-lgdiplus", "-lshell32",
           "-luser32", "-lgdi32", "-lole32", "-lmsimg32", "-ladvapi32", "-lshlwapi", "-luuid", "-lpsapi")

function Build-Exe([string]$srcFile, [string]$rcFile, [string]$outName) {
    $obj = Join-Path $res ("r_" + [guid]::NewGuid().ToString("N").Substring(0, 8) + ".o")
    Push-Location $res
    & windres $rcFile -O coff -o $obj
    Pop-Location
    & g++ @flags (Join-Path $root "src\$srcFile") $obj `
        -o (Join-Path $dist $outName) @libs
    Remove-Item $obj -ErrorAction SilentlyContinue
}

# ---- 主程序与三个小工具（安装程序最后编，要嵌 zip）
Build-Exe "ZoomLens.cpp"  "app.rc"    "文字放大镜.exe"
Build-Exe "Guard.cpp"     "guard.rc"  "完整性校验.exe"
Build-Exe "Repair.cpp"    "repair.rc" "自动修复.exe"
Build-Exe "Uninstall.cpp" "uninst.rc" "卸载程序.exe"

# ---- 运行库 DLL
foreach ($dll in @("libgcc_s_seh-1.dll", "libstdc++-6.dll", "libwinpthread-1.dll")) {
    $src = Join-Path $mingw $dll
    if (Test-Path $src) { Copy-Item $src $dist -Force } else { Write-Warning "缺少 $dll" }
}

# ---- 生成完整性清单（清单本身和安装程序不参与校验）
$manifestFiles = @(
    "文字放大镜.exe", "完整性校验.exe", "自动修复.exe", "卸载程序.exe",
    "libgcc_s_seh-1.dll", "libstdc++-6.dll", "libwinpthread-1.dll"
)
$lines = foreach ($f in $manifestFiles) {
    $p = Join-Path $dist $f
    if (Test-Path $p) {
        $h = (Get-FileHash $p -Algorithm SHA256).Hash.ToLower()
        "$h $f"
    }
}
Set-Content -LiteralPath (Join-Path $dist "guard.manifest") -Value $lines -Encoding ascii
Write-Host "guard.manifest: $($lines.Count) files"

# ---- 打包 payload 并编译安装程序
$payload = Join-Path $res "payload.zip"
Remove-Item $payload -ErrorAction SilentlyContinue
$payloadFiles = $manifestFiles + @("guard.manifest", "ZoomLens.ini")
$existing = $payloadFiles | ForEach-Object { Join-Path $dist $_ } | Where-Object { Test-Path $_ }
Compress-Archive -Path $existing -DestinationPath $payload -Force

Build-Exe "Setup.cpp" "setup.rc" "安装程序.exe"

Remove-Item $payload -ErrorAction SilentlyContinue

Get-ChildItem $dist | Select-Object Name, Length | Sort-Object Name | Format-Table -AutoSize
Write-Host "built -> $dist"
