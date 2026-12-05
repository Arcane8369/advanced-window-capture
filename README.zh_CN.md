# Advanced Window Capture

> [English](README.md) | 简体中文

**让 OBS 能采集那些「OBS 明明看得见、却抓不到」的窗口。**

这是一个 OBS Studio 的独立插件。它不修改 OBS 本体，也不修改游戏或目标程序，
装好后在 OBS 里会多出一个叫「高级窗口采集」的采集源，用法和原生「窗口采集」几乎一样。

> ⚠️ **本项目绝大部分代码由 AI 完成，仓库提交与审阅也由 AI 完成，不对代码质量与兼容性作任何保证。**
> 使用前请先读文末的 [关于 AI 开发](#关于-ai-开发请务必阅读)。

---

## 这个插件解决什么问题

很多游戏会把一些界面做成**独立的窗口**，比如游戏内嵌的网页（公告、活动、登录页）。
这类窗口有一个共同特点：它们被标记为「工具窗口」（`WS_EX_TOOLWINDOW`）。

OBS 原生的「窗口采集」在枚举窗口时会**直接跳过**这类窗口，所以你在下拉列表里根本找不到它，
手工输入名字也匹配不上——不管你做什么设置都不行，这是写死在 OBS 代码里的过滤规则。

本插件就是把这条规则**做成了一个开关**（默认打开），其余逻辑保持和原生一致。
于是这类窗口就能像普通窗口一样被采集、裁剪、缩放、叠加，正常参与直播。

原生「窗口采集」**完全不受影响**：它还在，行为不变，你可以随时在两个采集源之间选。

## 初衷与适用范围

最初是为了解决 **明日方舟：终末地** 直播里的一个具体问题：
游戏内的网页 UI 窗口（`UIPlatform`）无法被 OBS 采集，导致公告、网页活动、登录页
没法出现在直播画面里。  
理论上 明日方舟 也能用（？）

但这不是一个只对某一个游戏有效的补丁。**任何**满足下面条件的窗口都能用它采集：

- 是一个独立的顶层窗口（有自己的 HWND）
- 被标记为工具窗口，或带有 Owner（比如挂在游戏主窗口下）
- 能被 Windows 正常显示出来

换句话说：只要是 OBS 原生「看不见」而同类的普通窗口「看得见」，它大概率就能采。

## 功能特性

| 功能 | 说明 |
|---|---|
| 采集工具窗口 | 核心功能，OBS 原生做不到 |
| 三种采集方式 | 自动 / WGC（Windows Graphics Capture）/ BitBlt，自动模式优先 WGC |
| 三种匹配方式 | 按进程名、窗口类名、窗口标题匹配，支持 `*` `?` 通配 |
| 自动重新定位 | 窗口关闭重开、游戏重启后自动找到新窗口，不用手动改设置 |
| 捕获音频 | 可选，采集目标窗口所属进程的声音（不受工具窗口限制影响） |
| 采集状态诊断 | 属性面板里直接显示当前用的哪种方式、卡在哪一步 |
| 中英双语 | 跟随 OBS 语言 |

同时具备原生窗口采集的常用能力：显示鼠标、仅采集客户区、强制 SDR、兼容模式。

## 系统要求

- Windows 10 2004 及以上（推荐 Windows 11）—— 音频采集用的进程回环从这个版本才提供
- OBS Studio **33.0.1**（开发与全部验证均基于此版本；更低版本未测试）
- 64 位 OBS

## 安装

从 [Releases](https://github.com/Arcane8369/advanced-window-capture/releases) 下载
`awc-window-capture-<版本>-win64.zip`，解压后把整个 `awc-window-capture` 文件夹放到
`C:\ProgramData\obs-studio\plugins\`，然后重启 OBS：

```
C:\ProgramData\obs-studio\plugins\awc-window-capture\
├── bin\64bit\awc-window-capture.dll
└── data\locale\{en-US,zh-CN}.ini
```

`bin\64bit\` 是 OBS 官方插件包的经典布局，loader 优先在这里找 dll，旧版 OBS 也能识别；
只有根目录直接放 dll 的新布局反而是较新版本才支持。**不需要动 OBS 安装目录。**

> 免安装版 / 便携版 OBS 请放到 `<OBS 根目录>\plugins\awc-window-capture\`，结构相同。
>
> 注意：**不要**放到旧的 `obs-plugins\64bit\` 目录。那里是 OBS 26 及更早的全局布局，
> 与本插件包不通用，同时存在会导致插件被加载两次。

## 使用

1. OBS → 来源 → `+` → 选择 **「高级窗口采集」**
2. 在「窗口」下拉里找到目标窗口，选中即可
3. 如果下拉里没有，把「进程名 / 窗口类名 / 窗口标题」手工填进去也能匹配
4. 三项匹配条件**留空表示不限制**，只填一项也可以

### 采集终末地 UIPlatform 的推荐设置

| 项 | 值 |
|---|---|
| 窗口标题 | `UIPlatform` |
| 窗口类名 | `Qt5158QWindowToolSaveBits` |
| 进程名 | **留空** |

进程名故意留空：游戏里存在**两个**标题都叫 `UIPlatform` 的窗口，分别由
`PlatformProcess.exe`（游戏内网页）和 `Endfield.exe`（账号登录）创建。
留空才能两个都匹配上；写死进程名就只认其中一个。

## 常见问题

**Q：加了源但一片黑 / 什么都没有？**
先看属性面板最下面的「采集状态」。它会告诉你当前是 WGC 还是 BitBlt、
有没有定位到窗口、失败原因是什么。同时 OBS 日志里会有一行 `[awc]` 开头的记录。

**Q：下拉列表里看不到我的窗口？**
1. 确认窗口当时是**可见的**（没被隐藏）
2. 确认「允许工具窗口」是勾选状态（默认勾选）
3. 有些窗口是别的主窗口的子窗口，这种暂不支持

**Q：勾了「捕获音频」但没声音？**
先确认目标程序本身在发声。插件按「窗口所属进程」采集，
如果那个进程压根没输出音频，采到的就是静音（这属于正常，不是故障）。
日志里每 5 秒会打印累计帧数和峰值，可以据此判断。

**Q：会不会影响我原来的窗口采集？**
不会。这是两个独立的采集源，原生那个没有做任何改动。

**Q：安全吗？需要装驱动或注入游戏吗？**
不需要。插件只用 Windows 公开的窗口枚举与图形捕获接口（WGC / GDI），
不注入进程、不读写游戏内存、不 Hook 渲染、不修改任何窗口属性。

## 已知限制

- 暂不支持：不可见窗口、最小化窗口、子窗口（`WS_CHILD`）、DWM 隐藏窗口
- BitBlt 模式是兜底方案：它是抓窗口的 GDI 表面，被其他窗口遮挡时会抓到遮挡物
- 音频按**进程**采集，无法只取某个窗口自己的声音（Windows 的限制）

## 卸载

删掉 `C:\ProgramData\obs-studio\plugins\awc-window-capture` 整个文件夹即可。

**没有注册表项、没有服务、没有驱动、不会残留。**

---

# 面向开发者

## 技术原理

原生采集器在 `libobs/util/windows/window-helpers.c` 的 `check_window_valid()` 里硬编码了三条过滤：

```c
if (ex_styles & WS_EX_TOOLWINDOW)  return false;   /* 第 304 行 */
if (styles & WS_CHILD)             return false;
if (!IsWindowVisible(window) || ...) return false;
```

本插件把第一条做成可配置项，其余保持与原生一致。

目标窗口的实测结构（终末地 `UIPlatform`）：

| 属性 | 值 |
|---|---|
| 进程名 | `PlatformProcess.exe`（✅ 稳定） |
| 窗口类名 | `Qt5158QWindowToolSaveBits`（✅ 稳定） |
| 窗口标题 | `UIPlatform`（✅ 稳定） |
| ExStyle | `0x00080080`（含 `WS_EX_TOOLWINDOW`） |
| Owner | `Endfield.exe` 的 `UnityWndClass`（**跨进程 Owner**） |
| PID / HWND | ⚠️ 每次运行都变，**不做匹配依据** |

## 设计要点

**1. WGC 通过动态加载复用，不复制实现**

插件对 OBS 自带的 `libobs-winrt.dll` 做 `os_dlopen` + `os_dlsym`，取 10 个函数
（与 OBS 自己的 `window-capture.c` 完全相同的做法）。不引入 C++/WinRT 依赖，
不复制 WGC 代码。ABI 已用 `tools/check-abi.ps1` 核对：全部为标量或不透明指针参数，
无结构体按值传递，x64 单一调用约定。

WinRT 初始化与采集线程由 libobs 核心负责（`libobs/obs-video.c:1023-1027`），
插件**不得重复调用**。

**2. 三种采集模式**

| 模式 | 行为 |
|---|---|
| AUTO | 优先 WGC，初始化失败后尝试 BitBlt |
| WGC | 仅 WGC，失败明确报错，不切换 |
| BitBlt | 仅 BitBlt，失败明确报错 |

**任何情况下都不回退到显示器采集。** 降级只发生在初始化失败，
不发生在「抓到黑帧」时——黑帧可能只是窗口本身是黑的。

**3. WGC 是变化驱动的**

静态窗口可能长时间不投递新帧（实测：公告页面 5 秒仅 1 帧）。
因此不能用「没收到新帧」判定采集失败，必须用 `winrt_capture_active()`
判断会话有效性，并保留最后一帧。

## 构建

| 依赖 | 版本 |
|---|---|
| Visual Studio | 2022/2026（MSVC v143+），需「使用 C++ 的桌面开发」 |
| Windows SDK | 10.0.26100.0 及以上 |
| CMake | ≥ 3.28 |
| OBS Studio | 33.0.1 x64（提供 `obs.dll` / `libobs-winrt.dll`） |
| OBS 源码 | tag `33.0.1`，放在 `_deps/obs-studio-33.0.1` |

```bash
# 获取 OBS 源码（只要头文件，不需要完整构建）
git clone --depth 1 --branch 33.0.1 https://github.com/obsproject/obs-studio.git _deps/obs-studio-33.0.1
```

```powershell
# 一键构建
powershell -NoProfile -ExecutionPolicy Bypass -File tools/build.ps1

# 或手动
cmake --preset release
cmake --build --preset release

# 安装到系统插件目录
cmake --install build/release --config Release --prefix "C:/ProgramData"
```

产物：`build/release/Release/awc-window-capture.dll`。
OBS 路径可在 `CMakePresets.json` 里配置，或用 `-DOBS_INSTALL_DIR=` / `-DOBS_SOURCE_DIR=` 覆盖。

打包发布用：

```powershell
powershell -ExecutionPolicy Bypass -File tools/package-release.ps1 -Version 0.1.0-unstable.1
```

产物在 `release/`，解压即得到上面那套 `bin\64bit` + `data\locale` 结构。

## 目录结构

```
src/                 插件源码（枚举 / 匹配 / WGC / BitBlt / 音频 / 视频源）
include/obsconfig.h  手写的 OBS 配置头（屏蔽 OBS 的 configure 流程）
cmake/FindOBS.cmake  定位 OBS，并从 obs.dll 导出表现场生成 obs.lib
tests/               独立验证程序（不依赖 OBS 即可运行）
tools/               构建、ABI 核对、窗口侦察脚本
docs/                调研报告与各项实机验证记录
data/locale/         中英文语言文件
```

## 已踩过的坑

| 现象 | 原因 | 解法 |
|---|---|---|
| CMake 报「无法识别 C 编译器」，`cl.exe` 明明存在 | 环境里同时有 `HTTP_PROXY`/`http_proxy` 两套变量，MSBuild 构造子进程环境字典时键名冲突（MSB6001） | 清掉小写副本，`tools/build.ps1` 已自动处理 |
| 大量莫名其妙的「未声明标识符」语法错误 | 源码含中文注释，MSVC 默认按 GBK 解码 UTF-8，某些字节吞掉行尾换行 | 编译加 `/utf-8`（已在 CMakeLists 固定） |
| PowerShell 脚本报「意外的标记 }」 | PS 5.1 默认按 ANSI 读 `.ps1`，UTF-8 中文变乱码后引号失衡 | 所有 `.ps1` 存为 **UTF-8 with BOM** |
| `wprintf` 输出中文到文件全是乱码 | CRT 按当前代码页转换 | `_setmode(_fileno(stdout), _O_U8TEXT)` |
| XLNK1107 无法读取 obs.dll | 把 DLL 当作可链接库传给了链接器 | 用 `INTERFACE IMPORTED` 目标指向现场生成的 `obs.lib` |
| `gs_texture_create` 返回 NULL | 传了指向 NULL 的指针，D3D11 后端因此走 `InitSRD`，用 `pSysMem = NULL` 调 `CreateTexture2D` | 传裸 `NULL`，与原生 `dc-capture.c` 一致 |
| 原版窗口采集的 BitBlt 在本机完全不出画面 | 原生默认走 `gs_texture_create_gdi` + `IDXGISurface1::GetDC`，该路径在本机不可用 | 本插件走「普通纹理 + `gs_texture_set_image`」（等价原生 compat 模式），反而可用 |

## 项目状态

| 阶段 | 内容 | 状态 |
|---|---|---|
| 0 | 源码调研、方案设计 | ✅ |
| 1 | WGC 可行性独立验证 | ✅ |
| 2 | 项目脚手架 | ✅ |
| 3 | 窗口枚举 + 匹配 + WGC 采集 | ✅ 已在 OBS 内出画面 |
| 4 | BitBlt 后端 + AUTO 降级 | ✅ 已实机验证 |
| 5 | 音频采集（进程回环） | ✅ |
| 6 | 同分择优（双 UIPlatform 场景） | ✅ |
| 7 | 打包分发 | ✅ |

当前版本可作为独立采集源正常使用；长时间运行稳定性尚未做压测。

## 文档

验证记录都在 `docs/`，每一项都有实测数据而非推测：

| 文件 | 内容 |
|---|---|
| `docs/phase1-research.md` | OBS 33.0.1 源码调研：过滤点、可复用接口 |
| `docs/architecture.md` | 技术架构、模块划分、风险清单 |
| `docs/wgc-test-report.md` | WGC 可行性验证（HRESULT、帧尺寸、非黑像素占比） |
| `docs/obs-integration-test.md` | OBS 内集成验证：源加载、定位、帧流入 |
| `docs/audio-test.md` | 音频采集实现与实测 |
| `docs/bitblt-test.md` | BitBlt 后端验证与缺陷记录 |
| `docs/enum-match-test.md` | 枚举差异、匹配、同分择优实测 |

## 关于 AI 开发（请务必阅读）

**本项目绝大部分代码由 AI 生成，仓库的提交与审阅同样由 AI 完成，未经人工逐行代码审查。**
真人参与的部分主要是提出需求、判断方向，以及在真机上验证结果是否符合预期。

***

### 不做什么保证

本项目**不对以下任何一项作出保证**：

- **代码质量** —— 未经专业代码审计，可能存在设计缺陷、资源泄漏、竞态条件
- **兼容性** —— 仅在 README 所列的单一环境组合上验证过；其他 OBS 版本、Windows 版本、
  GPU / 驱动组合、多显示器与多 DPI 场景**均未测试**，可能直接无法工作
- **稳定性** —— 未做长时间运行压测；持续数小时的直播场景下表现未知
- **安全性** —— 虽然设计上不注入进程、不读写游戏内存、不修改窗口属性，
  但这一结论来自代码本身，未经独立安全评估
- **适用性** —— 不保证能采集你想要的某个特定窗口，也不保证采集结果符合你的预期

**使用本项目的风险由使用者自行承担。** 若用于商业直播或不可中断的场合，
请务必提前充分测试，并准备好备用方案（例如改用显示器采集 + 裁剪）。

### 哪些内容是可信的

相对地，`docs/` 下的验证记录是**真实执行过**的：每个结论都附有运行日志、HRESULT、
帧尺寸、非黑像素占比、截图等原始数据，可以自行复核，也可以按文档里的命令复现。
这部分不是"AI 推测"，而是"AI 提议、在真机上跑出来的结果"。

但要注意：验证覆盖的是**已验证的那几条路径**，没有覆盖的路径等同于没有保证。

## 许可证与版权

**GPL-2.0**（见 `LICENSE`）。

**2026 © Arcane**，本项目以 GPL-2.0 协议开源。

选择 GPL-2.0 的原因：BitBlt 后端的实现思路来自 obs-studio 的
`plugins/win-capture/dc-capture.c`（虽有独立重写，但属于同一项目的衍生作品），
obs-studio 本身以 GPL-2.0 分发，因此本项目沿用同一协议。

复用范围：

| 来源 | 用途 | 方式 |
|---|---|---|
| `libobs-winrt/winrt-capture.h` | WGC 接口声明 | 运行期动态加载，未复制代码 |
| `plugins/win-capture/dc-capture.c` | BitBlt 采集思路 | 独立重写，未复制代码 |
| `plugins/win-capture/window-capture.c` | 视频源生命周期结构 | 参照重写，逻辑独立 |
| `libobs/util/windows/window-helpers.h` | 窗口信息获取 | 调用 obs.dll 导出函数 |
