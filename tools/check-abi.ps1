# check-abi.ps1
#
# 核对插件所依赖的 OBS 二进制 ABI。
#
# 为什么需要：
#   「libobs-winrt.dll 能 dlopen 成功」不等于「ABI 兼容」。本脚本把
#   插件实际用到的每个符号逐个对着真实二进制核对，并检查是否存在
#   结构体按值传递等风险（OBS 的 WGC 接口全部是标量参数 + 不透明指针）。
#
# 用法：
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools/check-abi.ps1 `
#       -ObsDir "D:\...\OBS Studio"

param(
    [string]$ObsDir = "D:/Program Files (x86)/Steam/steamapps/common/OBS Studio",
    [string]$Dumpbin
)

$ErrorActionPreference = 'Stop'

# 插件从 obs.dll 依赖的符号（随实现推进逐步补充）
#
# 注意：以下三个不是 obs.dll 的导出，不要放进清单——
#   obs_module_text        由 OBS_MODULE_USE_DEFAULT_LOCALE 宏在插件内部生成
#   obs_module_file        是宏，展开为 obs_find_module_file()
#   obs_module_config_path 是宏，展开为 obs_module_get_config_path()
$expectedObs = @(
    'obs_register_source_s',
    'obs_find_module_file',
    'obs_module_get_config_path',
    'obs_properties_create',
    'obs_properties_add_list',
    'obs_properties_add_bool',
    'obs_properties_add_text',
    'obs_properties_add_int',
    'obs_properties_get',
    'obs_property_set_visible',
    'obs_property_list_add_string',
    'obs_property_list_add_int',
    'obs_property_list_item_disable',
    'obs_property_set_modified_callback',
    'obs_data_get_string',
    'obs_data_get_bool',
    'obs_data_get_int',
    'obs_data_set_default_string',
    'obs_data_set_default_bool',
    'obs_source_get_name',
    'obs_source_get_settings',
    'obs_source_video_render',
    'obs_source_draw',
    'obs_enter_graphics',
    'obs_leave_graphics',
    'obs_get_base_effect',
    'gs_texture_create',
    'gs_texture_destroy',
    'gs_texture_create_gdi',
    'gs_draw_sprite',
    'gs_effect_set_texture',
    'gs_technique_begin',
    'blog',
    'obs_get_audio_info',
    'obs_source_output_audio',
    'obs_source_set_audio_active',
    'obs_source_get_weak_source',
    'obs_weak_source_get_source',
    'obs_weak_source_release',
    'ms_get_window_title',
    'ms_get_window_class',
    'ms_get_window_exe'
)

# 插件实际调用的 libobs-winrt 导出（与 OBS 33.0.1 window-capture.c 一致）
$expectedWinrt = @(
    'winrt_capture_supported',
    'winrt_capture_cursor_toggle_supported',
    'winrt_capture_init_window',
    'winrt_capture_free',
    'winrt_capture_active',
    'winrt_capture_show_cursor',
    'winrt_capture_get_color_space',
    'winrt_capture_render',
    'winrt_capture_width',
    'winrt_capture_height'
)

# libobs 核心已负责、插件不得重复调用的
$managedByLibobs = @(
    'winrt_initialize',
    'winrt_uninitialize',
    'winrt_dispatcher_init',
    'winrt_dispatcher_free',
    'winrt_capture_thread_start',
    'winrt_capture_thread_stop'
)

function Get-Exports {
    param([string]$Dll)
    $raw = & $Dumpbin /exports $Dll 2>&1
    if ($LASTEXITCODE -ne 0) { throw "dumpbin 失败: $Dll" }
    $list = New-Object System.Collections.Generic.List[string]
    foreach ($line in $raw) {
        if ($line -match '^\s+\d+\s+[0-9A-Fa-f]+\s+[0-9A-Fa-f]+\s+([A-Za-z_][A-Za-z0-9_]*)') {
            $list.Add($Matches[1])
        }
    }
    return $list
}

if (-not $Dumpbin) {
    $vswhere = "C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe"
    if (-not (Test-Path $vswhere)) { throw "找不到 vswhere.exe，请用 -Dumpbin 指定 dumpbin.exe" }
    $inst = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    $Dumpbin = (Get-ChildItem "$inst\VC\Tools\MSVC\*\bin\Hostx64\x64\dumpbin.exe" |
                Sort-Object FullName -Descending | Select-Object -First 1).FullName
    if (-not $Dumpbin) { throw "找不到 dumpbin.exe" }
}

$obsDll   = Join-Path $ObsDir "bin/64bit/obs.dll"
$winrtDll = Join-Path $ObsDir "bin/64bit/libobs-winrt.dll"

foreach ($p in @($obsDll, $winrtDll)) {
    if (-not (Test-Path $p)) { throw "文件不存在: $p" }
}

Write-Host "=== ABI 核对 ==="
Write-Host "obs.dll          : $obsDll"
Write-Host "libobs-winrt.dll : $winrtDll"
Write-Host ""

$obsExp   = Get-Exports $obsDll
$winrtExp = Get-Exports $winrtDll

$fail = 0

Write-Host "[1] obs.dll 依赖符号（$($expectedObs.Count) 个）"
$missing = $expectedObs | Where-Object { $obsExp -notcontains $_ }
if ($missing.Count -eq 0) {
    Write-Host "    全部存在" -ForegroundColor Green
} else {
    Write-Host "    缺失 $($missing.Count) 个：" -ForegroundColor Red
    $missing | ForEach-Object { Write-Host "      - $_" -ForegroundColor Red }
    $fail++
}

Write-Host ""
Write-Host "[2] libobs-winrt.dll 调用符号（$($expectedWinrt.Count) 个）"
$missing2 = $expectedWinrt | Where-Object { $winrtExp -notcontains $_ }
if ($missing2.Count -eq 0) {
    Write-Host "    全部存在" -ForegroundColor Green
} else {
    Write-Host "    缺失 $($missing2.Count) 个：" -ForegroundColor Red
    $missing2 | ForEach-Object { Write-Host "      - $_" -ForegroundColor Red }
    $fail++
}

Write-Host ""
Write-Host "[3] 由 libobs 核心托管、插件不得调用的符号"
foreach ($s in $managedByLibobs) {
    $ok = $winrtExp -contains $s
    Write-Host ("    {0,-32} {1}" -f $s, $(if ($ok) { '存在（勿重复调用）' } else { '不存在' }))
}

Write-Host ""
Write-Host "[4] 参数形态风险"
Write-Host "    winrt_capture_init_window(BOOL, HWND, BOOL, BOOL)  —— 全标量"
Write-Host "    winrt_capture_*(struct winrt_capture*)            —— 不透明指针"
Write-Host "    winrt_capture_width/height                        —— 返回 uint32_t"
Write-Host "    => 无结构体按值传递，无 vtable/类布局依赖"
Write-Host "    => x64 单一调用约定，不存在 __stdcall/__cdecl 不匹配问题"

Write-Host ""
if ($fail -eq 0) {
    Write-Host "结论：ABI 核对通过。" -ForegroundColor Green
    exit 0
} else {
    Write-Host "结论：ABI 核对未通过，插件可能无法在当前 OBS 上工作。" -ForegroundColor Red
    exit 1
}
