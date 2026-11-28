# 阶段 1：源码调研与技术架构

**调研对象**：OBS Studio 33.0.1（源码 tag `33.0.1`，已克隆至 `obs-awc/obs-src`）
**目标窗口**：《明日方舟：终末地》`UIPlatform`
**本机环境**：OBS 33.0.1 Steam 版 `D:\Program Files (x86)\Steam\steamapps\common\OBS Studio`

---

## 1. 实测：目标窗口的真实结构

用 `tools/probe-windows.ps1` / `tools/probe-hwnd.ps1` 实地枚举（2026-11-28，游戏运行中）：

| 属性 | 实测值 | 说明 |
|---|---|---|
| HWND | `0x5D14DA` | 动态 |
| PID / 进程 | 12532 / `PlatformProcess.exe` | 与需求文档一致 |
| 类名 | `Qt5158QWindowToolSaveBits` | Qt 5.15.8 |
| 标题 | `UIPlatform` | |
| Style | `0x96000000` | `WS_POPUP|WS_VISIBLE|WS_CLIPSIBLINGS`，**不含 WS_CHILD** |
| ExStyle | `0x00080080` | `WS_EX_TOOLWINDOW` + `WS_EX_WINDOWEDGE` |
| Visible | `True` | |
| **Cloaked** | **0** | DWM 未隐藏，正在合成 |
| Rect | `0,0 2049x1153` | 与游戏窗口几乎完全重合 |
| Owner | `0xFA116E` | |
| GetParent | `0xFA116E` | **与 Owner 相同** |

### 1.1 三个关键发现

**发现 A：Owner 是另一个进程的主窗口。**
`0xFA116E` 属于 `Endfield.exe`（PID 22228），类名 `UnityWndClass`，标题 `Endfield`。也就是说 `UIPlatform` 是**跨进程 Owner 的顶层 Tool Window**，作为 Unity 游戏窗口的附属弹窗浮在上面。

**发现 B：`GetParent` 在这里等于 `GetWindow(GW_OWNER)`。**
因为窗口没有 `WS_CHILD`，`GetParent()` 返回的是 Owner 而非父窗口。需求文档的提醒是对的：**不能把 `GetParent()` 当父窗口用**，正确判定是 `(style & WS_CHILD) && GetParent(h)`。

**发现 C：`UIPlatform` 自身没有子 HWND。**
`EnumChildWindows` 在 depth 2 下只返回它自己。进程内另有 `Chrome_WidgetWin_0`（`0x31138`，1536x808）和 `Chrome_SystemMessageWindow`，但都是 **Owner 为 0 的独立顶层窗口且 `Visible=False`**。说明 CEF 内容由 Qt 侧合成到 `UIPlatform` 自己的窗口表面上 —— 这对 WGC 是**有利信号**：抓这个 HWND 就能拿到整块画面，不需要拼接子窗口。

### 1.2 对 OBS 原生采集的判定

`libobs/util/windows/window-helpers.c` 第 292-312 行：

```c
static bool check_window_valid(HWND window, enum window_search_mode mode)
{
	if (!IsWindowVisible(window) || (mode == EXCLUDE_MINIMIZED && (IsIconic(window) || IsWindowCloaked(window))))
		return false;
	...
	if (ex_styles & WS_EX_TOOLWINDOW)   /* ← 第 304 行，UIPlatform 死在这里 */
		return false;
	if (styles & WS_CHILD)
		return false;
	...
}
```

`UIPlatform` 的 ExStyle `0x80080` 含 `WS_EX_TOOLWINDOW(0x80)`，因此被 `check_window_valid` 排除；而 `ms_fill_window_list()`（下拉列表）、`ms_find_window()`（按名匹配）、`ms_find_window_top_level()`（WGC 用的顶层匹配）**全部**先过这个函数。所以：
- 下拉列表里看不到它；
- 即使硬塞 `title:class:exe` 字符串也匹配不到它。

这解释了「以前版本能采、现在不能」—— 不是游戏改了什么，是 OBS 侧的过滤规则（该过滤自 27.x 起长期存在，但窗口/版本组合可能触发不同路径）。

---

## 2. 可复用的 OBS 接口（全部来自 33.0.1 源码实证）

### 2.1 窗口信息获取（obs.dll 导出，可直接调用）

`libobs/util/windows/window-helpers.h`：

```c
EXPORT bool ms_get_window_exe(struct dstr *name, HWND window);
EXPORT void ms_get_window_title(struct dstr *name, HWND hwnd);
EXPORT void ms_get_window_class(struct dstr *window_class, HWND hwnd);
```

这三个是 `EXPORT`（即 obs.dll 导出），**不需要重新实现**。而 `check_window_valid()` 和 `window_rating()` 是 `static`，**必须自己写一份**。

### 2.2 WGC 采集（libobs-winrt.dll，动态加载）

`libobs-winrt/winrt-capture.h` 的 C 接口：

```c
EXPORT BOOL winrt_capture_supported();
EXPORT struct winrt_capture *winrt_capture_init_window(BOOL cursor, HWND window, BOOL client_area, BOOL force_sdr);
EXPORT void winrt_capture_free(struct winrt_capture *capture);
EXPORT BOOL winrt_capture_active(const struct winrt_capture *capture);
EXPORT BOOL winrt_capture_show_cursor(struct winrt_capture *capture, BOOL visible);
EXPORT void winrt_capture_render(struct winrt_capture *capture);
EXPORT uint32_t winrt_capture_width(const struct winrt_capture *capture);
EXPORT uint32_t winrt_capture_height(const struct winrt_capture *capture);
EXPORT enum gs_color_space winrt_capture_get_color_space(const struct winrt_capture *capture);
```

`window-capture.c` 的加载方式（第 301-330 行）证明这是**公开可用的动态加载模式**，不依赖导入库：

```c
static const char *const module = "libobs-winrt";
wc->winrt_module = os_dlopen(module);
load_winrt_imports(&wc->exports, wc->winrt_module, module);  // os_dlsym 逐个取函数
```

`libobs-winrt.dll` 确实随 33.0.1 安装包分发（`bin/64bit/libobs-winrt.dll`）。**我们的插件可以对同一个 DLL 做同样的 `os_dlopen` + `os_dlsym`，完全复用 OBS 的 WGC 实现**，不复制任何 WGC 代码。

内部实现（`winrt-capture.cpp:246-262`）用的是标准 `IGraphicsCaptureItemInterop::CreateForWindow(hwnd)`，失败会 `blog(LOG_ERROR, "CreateForWindow (0x%08X)", hr)`。这行日志是我们排查的重要依据。

### 2.3 渲染

`winrt_capture_render()` 内部已完成 `gs_draw_sprite` + 色彩空间/SDR 处理，源只需要：

```c
.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW | OBS_SOURCE_SRGB
.get_width  = 返回 winrt_capture_width()
.get_height = 返回 winrt_capture_height()
.video_render = 调 winrt_capture_render()
```

与原生 `window_capture` 完全一致（`window-capture.c:828-846`）。这意味着**输出的就是一个标准 OBS 视频源**，尺寸/裁剪/变换/滤镜全部自动可用。

### 2.4 BitBlt 备用

`plugins/win-capture/dc-capture.c` 的 `dc_capture_init/dc_capture_capture/dc_capture_render` 是普通 C 实现，需要**复制源码进插件**（非导出符号）。注意 OBS 是 GPL-2.0，复制后插件也必须是 GPL-2.0 —— 本项目按 GPL-2.0 发布，无冲突。

### 2.5 原生 `choose_method` 的一个坑

`window-capture.c:140-169`：`METHOD_AUTO` 时**默认走 BitBlt**，只有类名命中白名单（Chrome/Mozilla/Office/SDL_app…）才用 WGC。`Qt5158QWindowToolSaveBits` 不在名单里 → 自动模式下会被判成 BitBlt。

**本插件的 AUTO 策略必须反过来**：默认 WGC，失败再降级 BitBlt。

---

## 3. 技术架构

```
obs-awc/
├── CMakeLists.txt              # 独立 out-of-tree 工程
├── cmake/
│   └── FindOBS.cmake           # 定位 OBS 安装 + 生成导入库
├── src/
│   ├── plugin-main.c           # obs_module_load / 注册源
│   ├── awc-source.c            # obs_source_info 主体：create/update/tick/render/properties
│   ├── awc-enum.c / .h         # 自研窗口枚举（替代 check_window_valid）
│   ├── awc-match.c / .h        # 匹配评分 + 重定位
│   ├── awc-capture-wgc.c / .h  # libobs-winrt 动态加载封装
│   ├── awc-capture-dc.c / .h   # BitBlt 备用（改编自 dc-capture.c）
│   └── awc-diag.c / .h         # 诊断状态收集
└── data/locale/{en-US,zh-CN}.ini
```

### 3.1 源定义

```c
struct obs_source_info awc_source_info = {
    .id           = "awc_window_capture",       /* 与原生 window_capture 不冲突 */
    .type         = OBS_SOURCE_TYPE_INPUT,
    .output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW | OBS_SOURCE_SRGB,
    .get_name     = awc_getname,                 /* "Advanced Window Capture" */
    ...
};
```

不注册音频（阶段 4 再考虑 `WASAPI process capture`，那是另一个坑，先不做）。

### 3.2 自研枚举（核心差异点）

```c
BOOL CALLBACK awc_enum_proc(HWND hwnd, LPARAM lp) {
    if (!IsWindowVisible(hwnd)) return TRUE;              /* WGC 无法初始化不可见窗口 */
    LONG_PTR style   = GetWindowLongPtrW(hwnd, GWL_STYLE);
    LONG_PTR exstyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);

    if (style & WS_CHILD) return TRUE;                    /* 真·子窗口，跳过 */
    if ((exstyle & WS_EX_TOOLWINDOW) && !cfg->allow_tool) return TRUE;  /* ← 唯一放行点 */

    /* Owner 判定：只看 GW_OWNER，不看 GetParent */
    HWND owner = GetWindow(hwnd, GW_OWNER);

    RECT r; GetWindowRect(hwnd, &r);
    if (r.right - r.left < 8 || r.bottom - r.top < 8) return TRUE;  /* 排除 1x1 幽灵窗口 */
    ...
}
```

层级判定规则：

| 情形 | 判定 | 是否列出 |
|---|---|---|
| `!WS_CHILD && !owner` | 普通顶层窗口 | ✅ |
| `!WS_CHILD && owner` | Owner 附属窗口（UIPlatform 属于此类） | ✅ |
| `WS_CHILD` | 子窗口 | ❌ |
| `WS_EX_TOOLWINDOW` | Tool Window | 看「允许 Tool Window」开关 |
| `IsWindowVisible()==false` | 隐藏 | ❌（WGC 硬限制，见 3.4） |

### 3.3 匹配与重定位

存 `title:class:exe` 三要素（沿用 OBS 编码格式，`#`/`:` 转义），匹配优先级可配（exe+class+title / class+title / title）。给每个候选打 rating（0 最低），取最优。

重定位触发条件（`video_tick` 内检查）：
1. `!IsWindow(hwnd)` → 窗口被销毁；
2. `winrt_capture_active()` 返回 FALSE → 采集失效；
3. 采集尺寸变化超过阈值 → 重建。

重建间隔用定时器节流（沿用原生 `WC_CHECK_TIMER` 的 3 秒思路），避免每帧全量 `EnumWindows`。

### 3.4 已知限制（需如实告知）

WGC 无法初始化**不可见 / 已最小化**窗口。原生代码注释写得很直白（`window-capture.c:646`）：

> `/* If HWND is invisible, WGC module can't be initialized successfully */`

所以「窗口隐藏时继续出画面」在 WGC 下**不成立**。实际表现：隐藏时源冻结在最后一帧。要覆盖这个场景只能靠 BitBlt + `PrintWindow(PW_RENDERFULLCONTENT)`，而这对 CEF/Qt 窗口成功率未知（阶段 3 验证项）。

---

## 4. 构建方案

OBS 安装包**只带 DLL 和 PDB，不带头文件和导入库**（已确认：`find` 结果为空）。因此有三条路：

| 方案 | 代价 | 结论 |
|---|---|---|
| A. 完整编译 OBS | 需要 obs-deps + Qt，数 GB、1-2 小时 | 过度 |
| B. 用源码头文件 + 从 DLL 反生成导入库 | 中等，可控 | **采用** |
| C. 全动态加载（连 obs.dll 都 `GetProcAddress`） | 代码丑陋，宏/结构体无法动态化 | 不可行 |

**方案 B 细节**：
- 头文件：`obs-src/libobs/`（与 33.0.1 严格同版本）
- `obsconfig.h`：模板只有 7 个 `#define`（`obsconfig.h.in` 已确认），手写即可
- 导入库：`dumpbin /exports obs.dll` → `.def` → `lib /def:obs.def /machine:x64 /out:obs.lib`
- 输出：`awc-window-capture.dll` → 按插件包布局放到 `C:\ProgramData\obs-studio\plugins\<插件名>\`，**只新增文件，不碰任何原生 DLL**

需要确认的编译期依赖：`libobs/util/threading.h` 在 Windows 下可能引入 `deps/w32-pthreads` 头文件。如果编译报错，就从 OBS 官方 deps 仓库补该子模块（不改动 OBS 本体）。

---

## 5. 风险清单

| # | 风险 | 概率 | 缓解 |
|---|---|---|---|
| R1 | **WGC `CreateForWindow` 对跨进程 Owner 的 Tool Window 返回失败**（`E_INVALIDARG`/`E_ACCESSDENIED`） | 中 | 阶段 2 先用独立程序验证，不写插件。失败则测 `IGraphicsCaptureItemInterop` 直接调用、或用 `SetWindowLongPtr` 临时去掉 TOOLWINDOW 后立即恢复（仅内存态，不写盘、不改游戏文件） |
| R2 | 抓到全黑帧（Qt/CEF 用 DXGI 交换链但 WGC 拿不到表面） | 中 | 换 `client_area=true`；兜底 BitBlt / PrintWindow |
| R3 | 窗口被 DWM cloak（Cloaked≠0）时黑帧 | 低（实测 0） | 检测 `DWMWA_CLOAKED` 并在诊断中显示 |
| R4 | 游戏反作弊判定为注入 | 低 | 不注入、不 Hook、不读写游戏内存，只调 Win32/DWM 公开 API |
| R5 | 插件 ABI 与 33.0.1 不匹配导致加载失败 | 低 | 头文件与 DLL 严格同 tag；`obs_module_ver()` 返回 `LIBOBS_API_VER` |
| R6 | 每帧 `EnumWindows` 卡 UI（窗口多时） | 中 | 仅在 tick + 定时器内枚举，且缓存结果 |
| R7 | 窗口尺寸/DPI 变化导致画面错位 | 中 | 监控 `winrt_capture_width/height` 变化即重建 |

---

## 6. 阶段 2 的最小验证目标（已与用户确认：先独立验证）

先不写插件，先做一个**不依赖 OBS 的 30 行级 WGC 测试程序**：

1. 用 `IGraphicsCaptureItemInterop::CreateForWindow(UIPlatform)` 拿 item；
2. 判断是否成功，失败则打印 HRESULT；
3. 成功则抓一帧存 PNG，肉眼确认画面不是黑屏。

这一步把「抓不抓得到」和「插件写没写对」两件事彻底分开。只有它通过，才值得写插件。

---

*本文件随阶段推进持续更新。所有结论均对应 `obs-src` 中的具体文件与行号，可复核。*
