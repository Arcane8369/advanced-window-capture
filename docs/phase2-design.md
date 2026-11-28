# Advanced Window Capture — 开发方案

**依据**：OBS Studio 33.0.1 源码（`obs-awc/obs-src`，tag 33.0.1）逐行核对 + 本机实测
**定位**：不是"另一个窗口采集器"，而是**把 OBS 原生窗口采集的过滤条件参数化**
**前置调研**：见 `phase1-research.md`

---

## 1. 需求映射：原生有多少，我们就对齐多少

逐项对照 `plugins/win-capture/window-capture.c` 的实现，给出结论：

| 原生功能 | 源码位置 | 我们的做法 | 结论 |
|---|---|---|---|
| 窗口下拉列表 | `wc_properties` → `ms_fill_window_list(p, EXCLUDE_MINIMIZED, NULL)` | **必须自研**（该函数内部走 `check_window_valid`） | 重写 |
| 采集方式 Auto/BitBlt/WGC | `choose_method()` 第 140 行 | 自研，**AUTO 策略反过来**（默认 WGC） | 重写 |
| 匹配优先级 Title/Class/Exe | `window_rating()` 第 424 行（static） | 复刻算法 + 加通配符支持 | 重写 |
| 显示鼠标 | `cursor` → `winrt_capture_show_cursor` / `dc_capture.cursor` | 直接复用接口 | 复用 |
| 客户端区域（无边框） | `client_area` → `winrt_capture_init_window(..., client_area, ...)` | 直接透传 | 复用 |
| 强制 SDR | `force_sdr` → 同上 | 直接透传 | 复用 |
| 兼容性模式（BitBlt 专用） | `compatibility` → `dc_capture_init(..., compatibility)` | 直接透传 | 复用 |
| 捕获音频 | `setup_audio_source()` → 私有源 `wasapi_process_output_capture` | **原生路径走不通**，见 §6 | 重写 |
| Hook 信号（hooked/unhooked） | `signal_handler_add/signal` | 复刻，供脚本和高级场景用 | 重写 |
| 获取窗口信息 | `ms_get_window_title/class/exe` | **obs.dll 导出，直接调** | 复用 |
| 字符串编解码 | `ms_build_window_strings` | obs.dll 导出，但**我们不用这个编码**（见 §3.2） | 弃用 |
| 不可见/最小化/子窗口过滤 | `check_window_valid()` 第 292 行（static） | **本项目的核心差异点** | 重写 |

**一句话**：真正必须重写的只有「枚举 + 过滤 + 评分 + AUTO 策略 + 音频」，其余全部复用 OBS 现成接口。

---

## 2. 三个核心设计决策

### 决策一：过滤条件从"硬编码"变成"运行时开关"

`check_window_valid()` 现在是三段写死的 `return false`：

```c
if (ex_styles & WS_EX_TOOLWINDOW) return false;   /* 第 304 行 */
if (styles & WS_CHILD)            return false;   /* 第 306 行 */
if (!IsWindowVisible(window) || ...) return false;/* 第 297 行 */
```

我们把它拆成配置：

```c
struct awc_filter {
    bool allow_tool_window;   /* 默认 true  —— 本项目存在的前提 */
    bool allow_child;         /* 默认 false */
    bool allow_invisible;     /* 默认 false */
    bool allow_minimized;     /* 默认 false */
    bool allow_cloaked;       /* 默认 false */
    int  min_size;            /* 默认 8px，排除 1x1 幽灵窗口 */
};
```

### 决策二：必须区分「能列出来」和「能采到」

这是整个方案里最容易踩的坑，必须提前讲清楚：

| 开关 | 作用 | 能让画面出来吗 |
|---|---|---|
| 允许 Tool Window | 让 `UIPlatform` 出现在下拉框、能被匹配 | ✅ 能（WGC 支持，待 §10 实测确认） |
| 允许子窗口 | 让 `WS_CHILD` 窗口可选 | ⚠️ BitBlt 可以，WGC 待测 |
| 允许不可见窗口 | 让 `IsWindowVisible()==false` 的窗口可选 | ❌ **WGC 无法初始化**，只能退 `PrintWindow` |
| 允许最小化窗口 | 让 `IsIconic()` 的窗口可选 | ❌ 同上 |

WGC 的 `CreateForWindow` 对不可见/最小化窗口根本建立不了采集会话，这是 API 层限制，不是 OBS 的限制。原生代码里的注释也写明了：

> `/* If HWND is invisible, WGC module can't be initialized successfully */`（`window-capture.c:646`）

所以这后两个开关的真实语义是「**允许它出现在列表里并被选中**」，选中之后如果画面出不来，插件会在诊断区明确报「目标窗口不可见/已最小化，WGC 无法采集」并自动尝试 PrintWindow 兜底。**不会假装成功，也不会退回显示器采集。**

### 决策三：AUTO 策略与原生相反

原生 `choose_method()` 的 AUTO **默认走 BitBlt**，只有类名命中白名单（Chrome/Mozilla/Office/SDL_app…）才用 WGC。`Qt5158QWindowToolSaveBits` 不在名单里 → 原生 AUTO 会选 BitBlt。

我们反过来：**AUTO 默认 WGC，失败才降级 BitBlt**。理由：本项目目标窗口是 Qt + CEF 合成的，BitBlt 对 GPU 合成内容大概率拿不到；而 WGC 是 DWM 侧采集，不依赖窗口自身的消息泵。

---

## 3. 枚举模块（`awc-enum.c`）

### 3.1 枚举主体

```c
static BOOL CALLBACK awc_enum_proc(HWND hwnd, LPARAM lp)
{
    struct awc_enum_ctx *ctx = (struct awc_enum_ctx *)lp;

    LONG_PTR style   = GetWindowLongPtrW(hwnd, GWL_STYLE);
    LONG_PTR exstyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);

    /* 1. 子窗口：EnumWindows 本身不枚举子窗口，这里只做防御 */
    if ((style & WS_CHILD) && !ctx->filter.allow_child)  return TRUE;

    /* 2. Tool Window —— 原生在此处 return false，我们默认放行 */
    if ((exstyle & WS_EX_TOOLWINDOW) && !ctx->filter.allow_tool_window) return TRUE;

    /* 3. 可见性 */
    if (!IsWindowVisible(hwnd) && !ctx->filter.allow_invisible) return TRUE;

    /* 4. 最小化 */
    if (IsIconic(hwnd) && !ctx->filter.allow_minimized) return TRUE;

    /* 5. DWM cloak（UWP 挂起、虚拟桌面切换等） */
    if (awc_is_cloaked(hwnd) && !ctx->filter.allow_cloaked) return TRUE;

    /* 6. 尺寸过滤：排除 1x1 / 0x0 的幽灵窗口 */
    RECT r;
    if (!GetWindowRect(hwnd, &r)) return TRUE;
    if ((r.right - r.left) < ctx->filter.min_size ||
        (r.bottom - r.top) < ctx->filter.min_size) return TRUE;

    /* 7. 排除 OBS 自己的窗口，避免列表里出现自己 */
    DWORD pid;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == ctx->self_pid) return TRUE;

    awc_enum_add(ctx, hwnd);   /* 内部调 ms_get_window_title/class/exe */
    return TRUE;
}
```

### 3.2 层级判定（关键：不能用 `GetParent`）

§1 实测已经证明：`UIPlatform` 无 `WS_CHILD`，`GetParent()` 返回的就是 Owner。正确规则：

```c
enum awc_window_kind awc_classify(HWND hwnd)
{
    LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    HWND parent = GetParent(hwnd);              /* 仅当是 CHILD 时才是真父窗口 */
    HWND owner  = GetWindow(hwnd, GW_OWNER);    /* 所有权，与父子关系无关 */

    if (style & WS_CHILD)  return AWC_KIND_CHILD;        /* 真子窗口 */
    if (owner)             return AWC_KIND_OWNED;        /* 顶层但带 Owner（UIPlatform 属于此类） */
    return AWC_KIND_TOPLEVEL;
}
```

判定表：

| `WS_CHILD` | `GW_OWNER` | 判定 | 例子 |
|---|---|---|---|
| 有 | — | 子窗口 | 按钮、内嵌面板 |
| 无 | 有 | Owner 附属顶层窗口 | **`UIPlatform`** |
| 无 | 无 | 普通顶层窗口 | 记事本 |

> 注意：`GetParent()` 对 `CHILD` 窗口返回父窗口，对 `OWNED` 窗口返回 Owner，对普通顶层返回 NULL。它**不能**用来区分后两者。判断"是不是独立窗口"只看 `WS_CHILD`。

### 3.3 匹配与评分

不再用 OBS 的 `title:class:exe` 单字符串编码（`#`/`:` 转义容易出错，也无法表达"只按进程匹配"）。改用三个独立配置项：

```
match_exe    "PlatformProcess.exe"      ← 支持 * 通配，大小写不敏感
match_class  "Qt5158QWindowToolSaveBits"
match_title  "UIPlatform"
```

评分函数（沿用 OBS 思路，0 为最佳）：

```c
int awc_rate(HWND hwnd, const struct awc_match *m, enum window_priority prio)
{
    /* 逐项比较，支持 wcstr 通配；空字符串视为"不限制" */
    bool exe_ok   = match(m->exe,   cur_exe);
    bool class_ok = match(m->class, cur_class);
    int  title_d  = fuzzy_distance(m->title, cur_title);

    switch (prio) {
    case WINDOW_PRIORITY_EXE:   return exe_ok ? title_d : INT_MAX;
    case WINDOW_PRIORITY_CLASS: return class_ok ? title_d + (exe_ok ? 0 : 4096) : INT_MAX;
    case WINDOW_PRIORITY_TITLE: return title_d == 0 ? 0 : INT_MAX;
    }
}
```

全表扫描取最小分，`== 0` 提前退出（与原生的 `if (rating == 0) break;` 一致）。

---

## 4. 采集模块

### 4.1 WGC（主路径）

沿用原生做法：`os_dlopen("libobs-winrt")` + `os_dlsym`，函数指针表与原生 `struct winrt_exports` 完全一致（10 个函数）。**不复制任何 WGC 代码**，不引入 C++/WinRT 依赖到插件本体。

```c
/* 初始化（在 video_tick 里，obs_enter_graphics 之后） */
cap->wgc = exports.winrt_capture_init_window(cursor, hwnd, client_area, force_sdr);
if (!cap->wgc) { /* 记录 HRESULT 到诊断，降级 BitBlt */ }
```

### 4.2 BitBlt（备用路径）

改编 `plugins/win-capture/dc-capture.c`（普通 C，无外部依赖），额外增加一条 **`PrintWindow(PW_RENDERFULLCONTENT)`** 分支——这是唯一有可能拿到"不可见/被遮挡"窗口画面的公开 API，对 Qt/CEF 的成功率未知，作为实验性路径。

### 4.3 自动降级状态机

```
        ┌──────────┐  init 失败   ┌──────────┐  仍失败  ┌─────────────┐
        │  WGC     │────────────▶│  BitBlt  │────────▶│ PrintWindow │
        └──────────┘             └──────────┘         └─────────────┘
             ▲                        │                     │
             │  窗口重建 / 尺寸变化     │                     │
             └────────────────────────┴─────────────────────┘
```

降级只发生在**初始化失败**时，不发生在"抓到黑帧"时（黑帧可能是窗口本身是黑的，不能据此降级）。每级失败原因都写入诊断区。

---

## 5. 重定位与生命周期

| 场景 | 检测方式 | 动作 |
|---|---|---|
| 窗口销毁 | `!IsWindow(hwnd)` | 启动重定位计时器（1s），重新全表扫描 |
| 采集失效 | `winrt_capture_active() == FALSE` | 释放 + 重建 |
| 尺寸变化 | `winrt_capture_width/height` 与上次不符 | 重建（WGC 的 frame pool 尺寸固定） |
| 窗口最小化 | `IsIconic()` | 释放采集，保留 hwnd，恢复时重建 |
| OBS 场景切换/源隐藏 | `hide()` 回调 | 释放采集，`last_rect` 清零（同原生 `wc_hide`） |

错误退避：连续 N 次（默认 5）重建失败后停止重试，只保留诊断信息，避免空转刷日志。

---

## 6. 音频：原生路径不可用，必须自研

### 6.1 为什么走不通（已核实）

原生实现是**委托**给私有源：

```c
/* audio-helpers.c:42 */
*child = obs_source_create_private("wasapi_process_output_capture", name.array, wasapi_settings);
```

而该源内部找窗口用的是：

```c
/* win-wasapi.cpp:860 */
hwnd = ms_find_window(INCLUDE_MINIMIZED, priority, window_class.c_str(), title.c_str(), exe.c_str());
if (!hwnd) throw "Failed to find window";
```

`ms_find_window` 第一条就是 `check_window_valid` → **同样拒绝 `WS_EX_TOOLWINDOW`**。
所以即使我们视频采到了，只要勾上"捕获音频"，音频源就会抛 `Failed to find window`，且我们无法干预（`window` 字符串是它唯一的输入）。

### 6.2 解决方案

| 阶段 | 做法 | 工作量 |
|---|---|---|
| 阶段 4a | 属性里显示"捕获音频"，勾选时尝试原生路径；失败则在诊断区说明「目标为 Tool Window，原生音频源不支持」，画面不受影响 | 小 |
| 阶段 4b | 自研 `awc_process_audio` 私有源：`ActivateAudioInterfaceAsync` + `AUDCLNT_STREAMFLAGS_LOOPBACK` + `VAD_PROCESS_LOOPBACK`（Win10 2004+），**直接按 PID 采集**，绕过窗口枚举 | 中大 |

阶段 4b 是真正解决问题的路径，但属于独立子系统（WASAPI 环形缓冲、时间戳、音频格式转换），建议**单独排期**，不要和视频功能混在一起。终末地 Web UI 窗口大概率本身没有音频输出，实用性有限——这一点也建议先确认，避免做无用功。

---

## 7. 属性面板设计

对齐原生布局，新增项放在最前（因为它们是本插件存在的理由）。

| 分组 | 键名 | 控件 | 默认 | 说明 |
|---|---|---|---|---|
| **过滤** | `allow_tool_window` | bool | **true** | 允许 Tool Window（本项目必需） |
| | `allow_child` | bool | false | 允许子窗口 |
| | `allow_invisible` | bool | false | 允许不可见窗口 |
| | `allow_minimized` | bool | false | 允许最小化窗口 |
| | `min_size` | int | 8 | 最小尺寸过滤 |
| **窗口** | `window_list` | list | — | 下拉，取自自研枚举；首项为「[选择窗口]」且禁用 |
| | `match_exe` | text | — | 进程名，支持 `*`，可手填 |
| | `match_class` | text | — | 类名，可手填 |
| | `match_title` | text | — | 标题，可手填 |
| **采集** | `method` | list | AUTO | 自动 / WGC / BitBlt |
| | `priority` | list | Title | 标题 / 类名 / 进程 |
| | `cursor` | bool | true | 显示鼠标 |
| | `client_area` | bool | true | 客户端区域（无边框） |
| | `force_sdr` | bool | false | 强制 SDR |
| | `compatibility` | bool | false | 兼容性模式（仅 BitBlt 可见） |
| | `capture_audio` | bool | false | 捕获音频 |
| **诊断** | `diag_info` | info | — | 只读多行：HWND / 进程 / 类名 / 实际采集方式 / 采集尺寸 / 最后错误 |

联动规则（复刻原生 `update_settings_visibility`）：

- 选 BitBlt → 显示 `compatibility`，隐藏 `client_area` / `force_sdr`
- 选 WGC → 显示 `client_area` / `force_sdr`，隐藏 `compatibility`
- `cursor` 在 WGC 下需 `winrt_capture_cursor_toggle_supported()` 为真才显示
- 「下拉选择」写入三个 `match_*` 字段；手动改字段则下拉框置为「[自定义]」

**关键交互**：因为不可见窗口默认不列出，用户想选 `UIPlatform` 时若它当时不在屏上，列表里就没有。所以必须允许**直接手填三个字段**——这也是需求里「自定义进程」这一条的落点。

---

## 8. 源码结构

```
obs-awc/
├── CMakeLists.txt
├── cmake/FindOBS.cmake           # 定位 OBS 安装 + 生成/复用导入库
├── src/
│   ├── plugin-main.c             # OBS_DECLARE_MODULE + obs_register_source
│   ├── awc-source.c              # obs_source_info：create/update/tick/render/hide/properties
│   ├── awc-enum.c / .h           # 枚举 + 过滤 + 层级判定
│   ├── awc-match.c / .h          # 通配匹配 + 评分 + 重定位
│   ├── awc-capture-wgc.c / .h    # libobs-winrt 动态加载封装
│   ├── awc-capture-dc.c / .h     # BitBlt + PrintWindow（改编自 dc-capture.c）
│   ├── awc-diag.c / .h           # 诊断状态收集与格式化
│   └── awc-audio.c / .h          # 阶段 4：自研 PID 级 loopback（预留）
├── data/locale/{en-US,zh-CN}.ini
└── tools/gen-import-lib.ps1      # dumpbin → .def → lib.exe
```

源 id 用 `awc_window_capture`，显示名 `Advanced Window Capture`，与原生 `window_capture` 完全并存，互不影响。

---

## 9. 构建方案（已实测验证）

OBS 安装包只有 DLL/PDB，没有头文件和 `.lib`。方案：

| 依赖 | 来源 | 状态 |
|---|---|---|
| libobs 头文件 | `obs-src/libobs`（同 tag 33.0.1） | ✅ 已有 |
| `pthread.h` | `obs-src/deps/w32-pthreads` | ✅ 已在克隆中 |
| `winrt-capture.h` | `obs-src/libobs-winrt` | ✅ 已有 |
| `obsconfig.h` | 手写（模板仅 9 个宏，含 `OBS_INSTALL_PREFIX`） | 待生成 |
| `obs.lib` | `dumpbin /exports obs.dll` → `.def` → `lib /def` | ✅ **已实测：1781 个导出符号，关键符号全在** |
| MSVC | VS Community 2026 / 14.52.37025 | ✅ 已装 |
| Windows SDK | `E:\Windows Kits\10` / 10.0.26100.0（含 cppwinrt） | ✅ 已装 |

链接选项：`/MT`（静态 CRT，避免与 OBS 自带 `vcruntime140.dll` 版本冲突）、`/std:c++17`、`UNICODE`。
输出：`awc-window-capture.dll`，放到 `C:\ProgramData\obs-studio\plugins\awc-window-capture\`（OBS 33 插件包布局），**只新增文件，不覆盖任何原生 DLL**。

卸载：删 DLL + `data/obs-plugins/awc-window-capture/` 即可，无注册表项、无驱动、无服务。

---

## 10. 验证矩阵（阶段 3 要逐项过）

| # | 场景 | 判定标准 | 已知风险 |
|---|---|---|---|
| V1 | 普通顶层窗口（记事本） | 列表可见、画面正常 | 低 |
| V2 | **`UIPlatform`（Tool Window）** | `CreateForWindow` 成功 + 画面非黑 | **R1，最关键** |
| V3 | Owner 附属窗口（非 Tool） | 正常 | 低 |
| V4 | 子窗口 | BitBlt 正常；WGC 待测 | 中 |
| V5 | 窗口最小化 | 诊断报"无法采集"，不崩 | 低 |
| V6 | 窗口隐藏 | `allow_invisible` 下可选，PrintWindow 成功率待测 | 高 |
| V7 | 窗口销毁重建 | 自动重定位到新 HWND | 中 |
| V8 | 游戏全屏 vs 窗口化 | 全屏下 WGC 是否仍可采 | 中 |
| V9 | 长时间运行（30 min） | 无内存增长、无句柄泄漏 | 中 |

---

## 11. 分阶段实施

| 阶段 | 内容 | 产出 |
|---|---|---|
| **0（已完成）** | 源码调研、环境验证、构建方案可行性 | 本文档 + `phase1-research.md` |
| **1** | 独立 WGC 验证程序（`test/wgc-test.cpp`），回答 V2 | `wgc-frame.png` + 结论 |
| **2** | 最小插件：能加载、能枚举、能选、能出画面 | `awc-window-capture.dll` |
| **3** | 跑完 §10 验证矩阵，记录失败项 | 验证报告 |
| **4** | 完整 UI、重定位、降级、诊断、本地化 | 完整插件 |
| **5** | 打包脚本 + 安装/卸载/更新说明 | 分发包 |

**下一步就是阶段 1**：编译 `wgc-test.cpp`，确认 WGC 到底能不能抓 `UIPlatform`。这个答案会决定整个方案是"一路顺风"还是"要打 R1 这场硬仗"。

---

*所有引用均对应 `obs-src` 具体文件行号，可用 `grep -n` 复核。*
