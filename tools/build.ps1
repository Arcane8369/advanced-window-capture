# build.ps1
#
# 一键构建。封装了两件容易被环境坑到的事：
#   1. 清理大小写重复的代理环境变量（否则 MSBuild 启动 cl.exe 时报 MSB6001）
#   2. 固定生成器与架构，避免误用 32 位或别的工具集
#
# 用法：
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools/build.ps1
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools/build.ps1 -Preset debug
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools/build.ps1 -Install   # 直接装进 OBS

param(
    [ValidateSet('release', 'debug')]
    [string]$Preset = 'release',
    [switch]$Install,
    [switch]$Clean
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

# ---------------------------------------------------------------- 环境清理
# 本机同时存在 HTTP_PROXY / http_proxy、HTTPS_PROXY / https_proxy 两套变量。
# MSBuild 的 ToolTask 在构造子进程环境字典时会因键名冲突抛异常（MSB6001），
# 表现为「无法识别 C 编译器」。清掉小写副本即可。
$cleaned = @()
foreach ($name in @('http_proxy', 'https_proxy', 'no_proxy', 'all_proxy')) {
    if (Test-Path "Env:$name") {
        Remove-Item "Env:$name" -ErrorAction SilentlyContinue
        $cleaned += $name
    }
}
if ($cleaned.Count -gt 0) {
    Write-Host "[build] 已清理重复的代理变量: $($cleaned -join ', ')" -ForegroundColor DarkGray
}

# ---------------------------------------------------------------- 构建
if ($Clean -and (Test-Path "build/$Preset")) {
    Write-Host "[build] 清理 build/$Preset" -ForegroundColor DarkGray
    Remove-Item "build/$Preset" -Recurse -Force
}

Write-Host "[build] 配置 ($Preset)..." -ForegroundColor Cyan
& cmake --preset $Preset
if ($LASTEXITCODE -ne 0) { throw "CMake 配置失败" }

Write-Host "[build] 编译..." -ForegroundColor Cyan
& cmake --build --preset $Preset
if ($LASTEXITCODE -ne 0) { throw "编译失败" }

$dll = "build/$Preset/Release/awc-window-capture.dll"
if ($Preset -eq 'debug') { $dll = "build/$Preset/Debug/awc-window-capture.dll" }

if (Test-Path $dll) {
    $size = [math]::Round((Get-Item $dll).Length / 1KB, 1)
    Write-Host ""
    Write-Host "[build] 产物: $dll ($size KB)" -ForegroundColor Green
} else {
    Write-Host "[build] 未找到产物 $dll" -ForegroundColor Yellow
}

# ---------------------------------------------------------------- 可选安装
if ($Install) {
    Write-Host "[build] 安装到 OBS..." -ForegroundColor Cyan
    & cmake --install "build/$Preset" --config Release --prefix "D:/Program Files (x86)/Steam/steamapps/common/OBS Studio"
    if ($LASTEXITCODE -ne 0) { throw "安装失败" }
    Write-Host "[build] 已安装。重启 OBS 生效。" -ForegroundColor Green
}
