# uninstall.ps1 —— 从 OBS 中移除 Advanced Window Capture
#
# 用法：
#   .\tools\uninstall.ps1                                  # 自动定位
#   .\tools\uninstall.ps1 -ObsDir "D:\...\OBS Studio"
#
# 依据安装时写入的 awc-install-manifest.json 精确删除；清单缺失时回退到已知路径。
# 不会删除 OBS 的任何原生文件。

[CmdletBinding()]
param(
    [string]$ObsDir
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

Write-Host "=== Advanced Window Capture 卸载 ===" -ForegroundColor Cyan

if (-not $ObsDir) {
    $guess = @(
        "C:\Program Files\obs-studio",
        "C:\Program Files (x86)\obs-studio",
        "C:\Program Files (x86)\Steam\steamapps\common\OBS Studio",
        "D:\Program Files (x86)\Steam\steamapps\common\OBS Studio"
    ) | Where-Object { Test-Path (Join-Path $_ "bin\64bit\obs64.exe") } | Select-Object -First 1

    if (-not $guess) { Fail "未能定位 OBS，请用 -ObsDir 指定" }
    $ObsDir = $guess
    Write-Host "自动定位到 OBS: $ObsDir"
}

$locked = Join-Path $ObsDir "obs-plugins\64bit\awc-window-capture.dll"
if (Test-FileLocked $locked) {
    Fail "插件 DLL 正被占用（OBS 正在运行），请先关闭 OBS 再卸载。"
}

$manifestPath = Join-Path $ObsDir "data\obs-plugins\awc-window-capture\install-manifest.json"
$legacyManifest = Join-Path $ObsDir "obs-plugins\64bit\awc-install-manifest.json"
if (-not (Test-Path $manifestPath) -and (Test-Path $legacyManifest)) { $manifestPath = $legacyManifest }
$files = @()

if (Test-Path $manifestPath) {
    $m = Get-Content $manifestPath -Raw -Encoding UTF8 | ConvertFrom-Json
    $files = @($m.files)
    Write-Host "依据清单卸载（安装于 $($m.installedAt)，版本 $($m.version)）"
} else {
    Write-Host "[提示] 未找到安装清单，按默认路径清理" -ForegroundColor Yellow
    $files = @(
        (Join-Path $ObsDir "obs-plugins\64bit\awc-window-capture.dll")
    ) + @(Get-ChildItem (Join-Path $ObsDir "data\obs-plugins\awc-window-capture") -Recurse -File -ErrorAction SilentlyContinue | ForEach-Object { $_.FullName })
}

$removed = 0
foreach ($f in $files) {
    if (Test-Path $f) {
        Remove-Item -LiteralPath $f -Force
        Write-Host "  已删除: $f"
        $removed++
    }
}

# 先删清单，否则下面的空目录清理会因为它而不成立
foreach ($mf in @($manifestPath, $legacyManifest)) {
    if ($mf -and (Test-Path $mf)) { Remove-Item $mf -Force }
}

foreach ($d in @(
        (Join-Path $ObsDir "data\obs-plugins\awc-window-capture\locale"),
        (Join-Path $ObsDir "data\obs-plugins\awc-window-capture"))) {
    if ((Test-Path $d) -and -not (Get-ChildItem $d -Force -ErrorAction SilentlyContinue)) {
        Remove-Item $d -Force
        Write-Host "  已删除空目录: $d"
    }
}

Write-Host ""
Write-Host "卸载完成，共删除 $removed 个文件。" -ForegroundColor Green
Write-Host "OBS 原生文件未被触碰。"
