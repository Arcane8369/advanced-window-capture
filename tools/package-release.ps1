# ---------------------------------------------------------------------------
# 打发布包：把 Release 产物整理成可直接解压的插件目录，并压成 zip
#
# 产物布局（与 OBS 官方插件包的经典布局一致，新旧版本都能识别）：
#
#   awc-window-capture\
#   ├── bin\64bit\awc-window-capture.dll
#   └── data\locale\{en-US,zh-CN}.ini
#
# 用法：
#   powershell -ExecutionPolicy Bypass -File tools\package-release.ps1
#   powershell -ExecutionPolicy Bypass -File tools\package-release.ps1 -Version 0.1.0-unstable.1
#
# 输出：release\<name>-<version>-win64.zip
# ---------------------------------------------------------------------------
[CmdletBinding()]
param(
    [ValidateSet('Debug', 'RelWithDebInfo', 'Release', 'MinSizeRel')]
    [string] $Configuration = 'Release',

    # 留空则读 CMakeLists.txt 里的 project(... VERSION x.y.z)
    [string] $Version = '',

    [string] $OutputDir = ''
)

$ErrorActionPreference = 'Stop'

$ProjectRoot = Resolve-Path -Path "$PSScriptRoot/.."
$ProductName = 'awc-window-capture'

if ( -not $Version ) {
    $CMakeFile = Join-Path $ProjectRoot 'CMakeLists.txt'
    $Match = Select-String -Path $CMakeFile -Pattern 'VERSION\s+([0-9]+\.[0-9]+\.[0-9]+)' | Select-Object -First 1
    if ( -not $Match ) { throw "无法从 CMakeLists.txt 解析版本号，请显式传 -Version" }
    $Version = $Match.Matches[0].Groups[1].Value
}

$DllPath = Join-Path $ProjectRoot "build/release/$Configuration/$ProductName.dll"
$LocaleDir = Join-Path $ProjectRoot 'data/locale'

if ( -not (Test-Path $DllPath) ) {
    throw "找不到构建产物：$DllPath`n请先执行 cmake --build build/release --config $Configuration"
}

$StageRoot = Join-Path $ProjectRoot 'build/package'
$StageDir = Join-Path $StageRoot $ProductName

# 每次重新铺，避免残留上一次的文件
if ( Test-Path $StageDir ) { Remove-Item -Recurse -Force $StageDir }

$BinDir = Join-Path $StageDir 'bin/64bit'
$StageLocaleDir = Join-Path $StageDir 'data/locale'
New-Item -ItemType Directory -Force -Path $BinDir, $StageLocaleDir | Out-Null

Copy-Item -Path $DllPath -Destination (Join-Path $BinDir "$ProductName.dll")
Copy-Item -Path (Join-Path $LocaleDir '*.ini') -Destination $StageLocaleDir

if ( -not $OutputDir ) { $OutputDir = Join-Path $ProjectRoot 'release' }
New-Item -ItemType Directory -Force -Path $OutputDir | Out-Null

$ZipName = "$ProductName-$Version-win64.zip"
$ZipPath = Join-Path $OutputDir $ZipName

if ( Test-Path $ZipPath ) { Remove-Item -Force $ZipPath }

Compress-Archive -Path $StageDir -DestinationPath $ZipPath -CompressionLevel Optimal

Write-Host "已生成 $ZipPath"
Write-Host '包内结构：'
Add-Type -AssemblyName System.IO.Compression.FileSystem
$Archive = [System.IO.Compression.ZipFile]::OpenRead($ZipPath)
try {
    $Archive.Entries | ForEach-Object {
        if ( $_.FullName -notlike '*/' ) { Write-Host "  $($_.FullName)" }
    }
} finally {
    $Archive.Dispose()
}
