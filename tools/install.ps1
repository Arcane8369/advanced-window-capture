# install.ps1 —— 把 Advanced Window Capture 安装到指定 OBS
#
# 用法：
#   .\tools\install.ps1                          # 自动找 OBS
#   .\tools\install.ps1 -ObsDir "D:\...\OBS Studio"
#   .\tools\install.ps1 -Force                   # OBS 正在运行时强制覆盖（不推荐）
#
# 只写入两个位置，不触碰 OBS 任何原生文件：
#   <OBS>\obs-plugins\64bit\awc-window-capture.dll
#   <OBS>\data\obs-plugins\awc-window-capture\locale\*.ini

[CmdletBinding()]
param(
    [string]$ObsDir,
    [string]$BuildDir = (Join-Path $PSScriptRoot "..\build\release"),
    [switch]$Force
)

$ErrorActionPreference = "Stop"

function Fail($msg) {
    Write-Host "[错误] $msg" -ForegroundColor Red
    exit 1
}

function Test-FileLocked($path) {
    if (-not (Test-Path $path)) { return $false }
    try {
        $fs = [IO.File]::Open($path, [IO.FileMode]::Open, [IO.FileAccess]::ReadWrite, [IO.FileShare]::None)
        $fs.Close()
        $fs.Dispose()
        return $false
    } catch {
        return $true
    }
}

function Find-Obs {
    $candidates = @()

    # 1) 注册表（官方安装版）
    foreach ($k in @("HKLM:\SOFTWARE\OBS Studio", "HKLM:\SOFTWARE\WOW6432Node\OBS Studio")) {
        if (Test-Path $k) {
            $loc = (Get-ItemProperty $k -ErrorAction SilentlyContinue)."InstallLocation"
            if ($loc) { $candidates += $loc }
        }
    }

    # 2) 常见路径
    $candidates += @(
        "C:\Program Files\obs-studio",
        "C:\Program Files (x86)\obs-studio",
        "D:\Program Files\obs-studio",
        "C:\Program Files (x86)\Steam\steamapps\common\OBS Studio",
        "C:\Program Files\Steam\steamapps\common\OBS Studio",
        "D:\Program Files (x86)\Steam\steamapps\common\OBS Studio",
        "D:\Program Files\Steam\steamapps\common\OBS Studio",
        "E:\SteamLibrary\steamapps\common\OBS Studio",
        "D:\SteamLibrary\steamapps\common\OBS Studio"
    )

    # 3) Steam 库配置里登记的路径
    foreach ($vdf in @(
            "C:\Program Files (x86)\Steam\steamapps\libraryfolders.vdf",
            "C:\Program Files\Steam\steamapps\libraryfolders.vdf",
            "D:\Program Files (x86)\Steam\steamapps\libraryfolders.vdf")) {
        if (Test-Path $vdf) {
            Select-String -Path $vdf -Pattern '"path"\s+"([^"]+)"' -AllMatches |
                ForEach-Object { $_.Matches } |
                ForEach-Object {
                    $base = $_.Groups[1].Value.Replace('\\', '\')
                    $candidates += (Join-Path $base "steamapps\common\OBS Studio")
                }
        }
    }

    foreach ($c in $candidates) {
        if ($c -and (Test-Path (Join-Path $c "bin\64bit\obs64.exe"))) { return (Resolve-Path $c).Path }
    }
    return $null
}

Write-Host "=== Advanced Window Capture 安装 ===" -ForegroundColor Cyan

if (-not $ObsDir) {
    $ObsDir = Find-Obs
    if (-not $ObsDir) {
        Fail "未能自动定位 OBS。请用 -ObsDir 指定，例如：-ObsDir `"D:\SteamLibrary\steamapps\common\OBS Studio`""
    }
    Write-Host "自动定位到 OBS: $ObsDir"
}
if (-not (Test-Path $ObsDir)) { Fail "目录不存在: $ObsDir" }

$obsExe = Join-Path $ObsDir "bin\64bit\obs64.exe"
if (-not (Test-Path $obsExe)) { Fail "不像 OBS 目录（缺 bin\64bit\obs64.exe）: $ObsDir" }

$dll = Join-Path $BuildDir "Release\awc-window-capture.dll"
if (-not (Test-Path $dll)) { $dll = Join-Path $BuildDir "awc-window-capture.dll" }
if (-not (Test-Path $dll)) { Fail "找不到构建产物，请先执行 tools\build.ps1 -Preset release（期望: $BuildDir\Release\awc-window-capture.dll）" }

$localeDir = Join-Path $PSScriptRoot "..\data\locale"
if (-not (Test-Path $localeDir)) { Fail "缺少语言文件目录: $localeDir" }

$targetDll = Join-Path $ObsDir "obs-plugins\64bit\awc-window-capture.dll"

# 用"能否独占写入"判断占用，而不是看进程名：只有目标目录里的 DLL 被加载才算冲突
if (Test-FileLocked $targetDll) {
    if (-not $Force) {
        Fail "目标 DLL 正被占用（通常是 OBS 正在运行）。请先关闭 OBS 再安装；或加 -Force 尝试覆盖。"
    }
    Write-Host "[警告] 目标 DLL 被占用，覆盖可能失败" -ForegroundColor Yellow
}
$targetLocale = Join-Path $ObsDir "data\obs-plugins\awc-window-capture\locale"

New-Item -ItemType Directory -Force -Path (Split-Path $targetDll) | Out-Null
New-Item -ItemType Directory -Force -Path $targetLocale | Out-Null

Copy-Item -Path $dll -Destination $targetDll -Force
Copy-Item -Path (Join-Path $localeDir "*.ini") -Destination $targetLocale -Force

$manifest = [ordered]@{
    name        = "Advanced Window Capture"
    version     = $(if ((Get-Item $dll).VersionInfo.FileVersion) { (Get-Item $dll).VersionInfo.FileVersion } else { "0.1.0 (dev)" })
    installedAt = (Get-Date).ToString("s")
    obsDir      = $ObsDir
    files       = @($targetDll) + (Get-ChildItem $targetLocale -Filter *.ini | ForEach-Object { $_.FullName })
}
$manifestPath = Join-Path $ObsDir "data\obs-plugins\awc-window-capture\install-manifest.json"
$manifest | ConvertTo-Json -Depth 4 | Set-Content -Path $manifestPath -Encoding UTF8

Write-Host ""
Write-Host "安装完成：" -ForegroundColor Green
Write-Host "  DLL      : $targetDll  ($([math]::Round((Get-Item $targetDll).Length/1KB,1)) KB)"
Write-Host "  语言文件 : $targetLocale"
Write-Host "  清单     : $manifestPath"
Write-Host ""
Write-Host "下一步：启动 OBS → 添加源 → 选「Advanced Window Capture」。"
Write-Host "卸载：tools\uninstall.ps1 -ObsDir `"$ObsDir`""
