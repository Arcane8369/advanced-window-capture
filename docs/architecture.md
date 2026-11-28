# 最终技术架构 · 项目目录 · Git 方案

**依据**：阶段 1 验证已通过（`wgc-test-report.md`），WGC 可捕获 `UIPlatform` 且画面正常。
**本文件是开工前的最终确认件，确认后才创建正式项目目录并初始化仓库。**

---

## 1. 范围界定

### 1.1 MVP 做什么

| # | 内容 |
|---|---|
| 1 | 独立 OBS 视频源 `Advanced Window Capture`，与原生「窗口采集」并存，互不影响 |
| 2 | 窗口枚举放行 `WS_EX_TOOLWINDOW` 顶层窗口（本项目唯一必须解决的过滤项） |
| 3 | 三种采集模式：AUTO / WGC / BitBlt，语义严格按 §3 |
| 4 | 进程名 + 类名 + 标题三项匹配，支持下拉选择与手工输入 |
| 5 | 窗口销毁后自动重定位（同一套三项匹配） |
| 6 | 显示鼠标、客户端区域、强制 SDR、兼容性模式（对齐原生） |
| 7 | 诊断信息：实际采集方式、HWND、采集尺寸、最后错误 |

### 1.2 明确不做（本阶段）

| 不做 | 原因 |
|---|---|
| 不可见 / 最小化 / 子窗口 / DWM Cloak 的过滤开关 | WGC 采不了前两者，做了也是假功能；按你的要求搁置 |
| `PrintWindow` 兜底 | 未验证，且会引入第三条路径，MVP 不碰 |
| 音频采集 | 原生路径对本窗口必然失败（`win-wasapi.cpp:860` 同用 `ms_find_window`），需自研 WASAPI loopback，单独排期 |
| 显示器采集降级 | 明确禁止 |
| 修改 OBS 本体 / 游戏本体 / 窗口属性 | 明确禁止 |

### 1.3 为将来留的口子（只留接口，不实现）

- `awc_capture_backend` 做成函数指针表，将来加 `PrintWindow` 只是多一个 backend 实现
- 音频预留 `audio_source` 指针字段与 `enum_active_sources` 回调（现在恒返回空）
- 过滤条件做成 `struct awc_filter`，现在只有一个 `allow_tool_window` 字段，将来加字段不改调用点

---

## 2. 源定义

```c
struct obs_source_info awc_source_info = {
    .id           = "awc_window_capture",     /* 与原生 window_capture 不冲突 */
    .type         = OBS_SOURCE_TYPE_INPUT,
    .output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW | OBS_SOURCE_SRGB,
    .get_name     = awc_getname,              /* "Advanced Window Capture" */
    .create       = awc_create,
    .destroy      = awc_destroy,
    .update       = awc_update,
    .get_defaults = awc_defaults,
    .get_properties = awc_properties,
    .video_tick   = awc_tick,
    .video_render = awc_render,
    .hide         = awc_hide,
    .get_width    = awc_width,
    .get_height   = awc_height,
    .video_get_color_space = awc_color_space,
    .icon_type    = OBS_ICON_TYPE_WINDOW_CAPTURE,
};
```

不设 `OBS_SOURCE_AUDIO`（音频未实现时不伪装成音频源）。

### 2.1 设置项（settings keys）

| 键 | 类型 | 默认 | 说明 |
|---|---|---|---|
| `match_exe` | string | `""` | 进程名，可含 `*`，大小写不敏感 |
| `match_class` | string | `""` | 窗口类名 |
| `match_title` | string | `""` | 窗口标题 |
| `method` | int | `0`(AUTO) | 0=AUTO 1=WGC 2=BitBlt |
| `priority` | int | `0`(TITLE) | 0=标题 1=类名 2=进程 |
| `cursor` | bool | `true` | 显示鼠标 |
| `client_area` | bool | `true` | 客户端区域（无边框） |
| `force_sdr` | bool | `false` | 强制 SDR |
| `compatibility` | bool | `false` | 兼容性模式（仅 BitBlt 生效） |
| `allow_tool_window` | bool | **`true`** | 允许 Tool Window（本插件存在的前提） |

三项 `match_*` 全空时，源不采集任何窗口，UI 显示「请选择窗口」。

---

## 3. 三种采集模式的精确语义

| 模式 | 行为 | 初始化失败时 |
|---|---|---|
| **AUTO** | 先用 WGC；WGC 初始化失败则尝试 BitBlt | 两种都失败 → 诊断区报错，画面为空，**绝不降级到显示器采集** |
| **WGC** | 只用 WGC | 报明确错误：「WGC 初始化失败 (HRESULT 0x…)」，**不偷偷换 BitBlt** |
| **BitBlt** | 只用 BitBlt | 报明确错误 |

关键约束：

1. **降级只发生在初始化失败**，不发生在"抓到黑帧"时。黑帧可能只是窗口本身是黑的，不能据此切换后端，否则会出现画面反复跳变的怪异行为。
2. 每次切换后端（重建）都写日志 + 更新诊断区，用户永远知道当前实际用的是哪条路径。
3. AUTO 的失败重试有退避：连续 5 次初始化失败后停止重试，只保留诊断，避免空转刷日志。

状态机：

```
         ┌─────────────┐
         │   IDLE      │  match_* 全空 / 窗口不存在
         └──────┬──────┘
                │ 找到窗口
         ┌──────▼──────┐   WGC init OK
         │  WGC_ACTIVE │◄──────────────┐
         └──────┬──────┘               │ 尺寸变化 / 窗口重建
                │ WGC init 失败         │
         ┌──────▼──────┐               │
         │ BITBLT_ACTIVE│──────────────┘
         └──────┬──────┘
                │ 都失败 ≥5 次
         ┌──────▼──────┐
         │  FAILED     │  仅保留诊断，定时重试
         └─────────────┘
```

（`WGC` 模式下 WGC 失败直接进 `FAILED`；`BitBlt` 模式跳过 WGC 状态。）

---

## 4. 模块划分

| 文件 | 职责 | 代码来源 |
|---|---|---|
| `plugin-main.c` | `OBS_DECLARE_MODULE`、`obs_module_load`、注册源、探测 `libobs-winrt` 可用性 | 自写（约 60 行） |
| `awc-source.c` | `obs_source_info` 全部回调、设置读写、属性面板、状态机 | 参照 `window-capture.c` 结构重写 |
| `awc-enum.c/.h` | `EnumWindows` + 自研过滤（放行 TOOLWINDOW）、层级判定、列表填充 | **自研**（核心差异点） |
| `awc-match.c/.h` | 通配匹配、评分、窗口查找与重定位 | 复刻 `window_rating` 并扩展通配 |
| `awc-backend-wgc.c/.h` | `os_dlopen("libobs-winrt")` + 10 个函数指针，封装 init/render/size/free | 复刻 `window-capture.c:53-105` 的导出表 |
| `awc-backend-dc.c/.h` | BitBlt 采集与渲染 | 改编 `dc-capture.c`（GPL-2.0） |
| `awc-diag.c/.h` | 诊断状态收集与格式化 | 自写 |
| `data/locale/*.ini` | 中英文界面文本 | 自写 |

**代码量预估**：约 1600–2000 行 C（不含本地化文本）。其中 BitBlt 部分约 400 行是改编，其余为自写。

---

## 5. 项目目录结构

```
advanced-window-capture/            ← Git 仓库根目录
├── .gitignore
├── .gitattributes                  ← 强制源码 LF，避免 Windows 上 CRLF 污染 diff
├── .clang-format                   ← 与 OBS 同风格
├── CMakeLists.txt                  ← 顶层，out-of-tree 构建
├── CMakePresets.json               ← debug / release 两套预设
├── LICENSE                         ← GPL-2.0（改编 dc-capture.c 需要）
├── README.md                       ← 构建、安装、卸载说明
├── cmake/
│   ├── FindOBS.cmake               ← 定位 OBS 安装 + 生成/复用导入库
│   └── obsconfig.h.in              ← 手写模板（9 个宏）
├── src/
│   ├── plugin-main.c
│   ├── awc-source.c
│   ├── awc-enum.c / awc-enum.h
│   ├── awc-match.c / awc-match.h
│   ├── awc-backend-wgc.c / awc-backend-wgc.h
│   ├── awc-backend-dc.c / awc-backend-dc.h
│   └── awc-diag.c / awc-diag.h
├── data/
│   └── locale/
│       ├── en-US.ini
│       └── zh-CN.ini
├── tools/
│   ├── gen-import-lib.ps1          ← dumpbin → .def → lib.exe
│   ├── build.ps1                   ← 一键构建
│   └── probe-windows.ps1           ← 窗口侦察（从调研阶段带过来）
├── tests/
│   └── wgc-test.cpp                ← 阶段 1 验证程序（保留，作回归用）
└── docs/
    ├── phase1-research.md
    ├── wgc-test-report.md
    └── architecture.md             ← 本文件
```

### 5.1 不纳入版本库的东西

| 排除 | 原因 | 替代方案 |
|---|---|---|
| `obs-src/`（65 MB OBS 源码） | 第三方代码，体积大，随时可按 tag 重新克隆 | `.gitignore` + CMake 变量 `OBS_SOURCE_DIR` 指向本地副本；README 写明 `git clone --depth 1 --branch 33.0.1` |
| `build/`、`*.obj`、`*.exe`、`*.pdb` | 构建产物 | `.gitignore` |
| `*.png`（测试截图） | 单张 429 KB，不是交付物 | 保留在本地，报告里引用路径 |
| `.vs/`、`CMakeUserPresets.json` | IDE 本地配置 | `.gitignore` |

> `obs-src` 只作为**头文件来源**，不参与编译进插件，也不修改它。这符合「不修改 OBS 本体」的要求。

---

## 6. Git 初始化方案

```powershell
cd C:\Users\admin\WorkBuddy\2026-11-28-14-37-16
mkdir advanced-window-capture
cd advanced-window-capture
git init -b main
git config core.autocrlf false          # 配合 .gitattributes，避免行尾被改写
# ... 写入文件 ...
git add .
git commit -m "chore: 初始脚手架（构建系统 + 目录结构 + 文档）"
```

要点：

1. **分支名 `main`**，不用 `master`。
2. **`core.autocrlf false` + `.gitattributes` 显式指定 `* text=auto eol=lf`**：源码统一 LF，避免以后在别的机器上 diff 全变。
3. **首个 commit 只放脚手架和文档，不放业务代码**：构建系统先跑通（能编译出空插件并被 OBS 加载），再往里填功能。这样任何编译问题都能立刻归因到构建配置，而不是业务代码。
4. **不建远程仓库**。你要推 GitHub/Gitee 时再 `git remote add`，仓库本身保持干净。需要的话我可以加 `.github/workflows/build.yml` 做 CI，但不是 MVP 必需。
5. **`LICENSE` 用 GPL-2.0**：BitBlt 部分改编自 OBS 的 `dc-capture.c`（GPL-2.0），整个插件必须同协议。README 里会注明来源。

---

## 7. 后续阶段

| 阶段 | 内容 | 验收标准 |
|---|---|---|
| **2** | 脚手架 + 最小插件 | OBS 能加载，日志出现模块加载记录，源列表能看到 `Advanced Window Capture` |
| **3** | 枚举 + 匹配 + WGC 采集 | 能选中 `UIPlatform` 并出画面 |
| **4** | BitBlt 后端 + AUTO 降级 + 诊断 UI | 三种模式各自行为符合 §3 |
| **5** | 完整属性面板 + 重定位 + 本地化 + 打包 | 安装/卸载/更新说明齐备 |

每个阶段结束都实际构建 + 在 OBS 里跑一遍，再进下一阶段。

---

## 8. 需要你确认的三件事

1. **项目目录名**：`advanced-window-capture`（放在当前工作区下）。想换名字现在说。
2. **仓库是否本地私有**（不建远程）。要不要顺手加 CI 配置。
3. **MIT 还是 GPL-2.0**：建议 GPL-2.0，因为 BitBlt 部分要改编 OBS 的 `dc-capture.c`。如果你希望 MIT，那 BitBlt 后端就得完全自己重写（WGC 部分不受影响，因为走的是动态加载）。

确认后我就建目录、初始化仓库、写脚手架。
