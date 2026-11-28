# Advanced Window Capture

OBS Studio 的独立窗口采集插件。**采集 OBS 原生「窗口采集」看不见的窗口**——具体来说，是带 `WS_EX_TOOLWINDOW` 的顶层窗口。

原生采集器在 `libobs/util/windows/window-helpers.c` 的 `check_window_valid()` 里硬编码了三条过滤：

```c
if (ex_styles & WS_EX_TOOLWINDOW)  return false;   /* 第 304 行 */
if (styles & WS_CHILD)             return false;
if (!IsWindowVisible(window) || ...) return false;
```

本插件把第一条做成开关（默认开启），其余保持与原生一致，从而让这类窗口可以像普通窗口一样被采集。原生「窗口采集」**完全不受影响**，两者并存、可自由选择。

## 当前目标窗口

《明日方舟：终末地》的 `UIPlatform`（游戏内网页 UI，承载公告 / 网页活动 / 账号登录）：

| 属性 | 值 |
|---|---|
| 进程名 | `PlatformProcess.exe`（✅ 稳定） |
| 窗口类名 | `Qt5158QWindowToolSaveBits`（✅ 稳定） |
| 窗口标题 | `UIPlatform`（✅ 稳定） |
| ExStyle | `0x00080080`（含 `WS_EX_TOOLWINDOW`） |
| Owner | `Endfield.exe` 的 `UnityWndClass`（**跨进程 Owner**） |
| PID / HWND | ⚠️ 每次运行都变，**不做匹配依据** |

## 项目状态

| 阶段 | 内容 | 状态 |
|---|---|---|
| 0 | 源码调研、方案设计 | ✅ 完成（`docs/phase1-research.md`、`docs/architecture.md`） |
| 1 | WGC 可行性独立验证 | ✅ 通过（`docs/wgc-test-report.md`） |
| 2 | 项目脚手架 + 可构建的空插件 | ✅ 完成 |
| 3 | 窗口枚举 + 匹配 + WGC 采集 | ✅ 完成，已在 OBS 内出画面（`docs/obs-integration-test.md`） |
| 4 | BitBlt 后端 + AUTO 降级 | ✅ 完成，已实机验证出画面（`docs/bitblt-test.md`） |
| 5 | 音频采集（进程回环） | ✅ 完成（`docs/audio-test.md`） |
| 6 | 同分 tie-break | ✅ 完成（`docs/enum-match-test.md` 第 7 节） |
| 7 | 打包与安装脚本 | ✅ 完成（`tools/install.ps1` / `uninstall.ps1`） |

当前 DLL 已可作为独立视频源使用，并在真实 OBS 中采集到 UIPlatform 画面。

## 环境要求

| 依赖 | 版本 | 说明 |
|---|---|---|
| Visual Studio | 2026（MSVC v14.52） | 需「使用 C++ 的桌面开发」工作负载 |
| Windows SDK | 10.0.26100.0 | 含 C++/WinRT（仅阶段 1 测试程序需要） |
| CMake | ≥ 3.28 | 本项目用 4.4.2 验证 |
| OBS Studio | 33.0.1 x64 | 提供 `obs.dll` / `libobs-winrt.dll` |
| OBS 源码 | tag `33.0.1` | 提供 libobs 头文件，放在 `_deps/obs-studio-33.0.1` |

OBS 源码可用一条命令获取（不需要完整构建）：

```bash
git clone --depth 1 --branch 33.0.1 https://github.com/obsproject/obs-studio.git _deps/obs-studio-33.0.1
```

## 构建

```powershell
# 一键构建（推荐）
powershell -NoProfile -ExecutionPolicy Bypass -File tools/build.ps1

# 或手动
cmake --preset release
cmake --build --preset release
```

产物：`build/release/Release/awc-window-capture.dll`

**OBS 安装路径与源码路径**在 `CMakePresets.json` 里配置，也可用 `-DOBS_INSTALL_DIR=` / `-DOBS_SOURCE_DIR=` 覆盖。

## 安装与卸载

OBS 33 起支持「插件包」布局，插件放在系统目录即可，**不需要动 OBS 安装目录**：

```
C:\ProgramData\obs-studio\plugins\awc-window-capture\
├── awc-window-capture.dll
└── data\
    └── locale\
        ├── en-US.ini
        └── zh-CN.ini
```

```powershell
# 一条命令安装到上面的布局
cmake --install build/release --config Release --prefix "C:/ProgramData"
```

如果用的是免安装版 OBS，把同样的目录放到 `<OBS 根目录>\plugins\awc-window-capture\`。

卸载：删掉 `<ProgramData>\obs-studio\plugins\awc-window-capture` 整个目录即可。
**没有注册表项、没有服务、没有驱动。**

## 设计要点

### 1. WGC 通过动态加载复用，不复制实现

插件对 OBS 自带的 `libobs-winrt.dll` 做 `os_dlopen` + `os_dlsym`，取 10 个函数（与 OBS 自己的 `window-capture.c` 完全相同的做法）。**不引入 C++/WinRT 依赖，不复制 WGC 代码。**

ABI 已核对（`tools/check-abi.ps1`）：这些函数全部接受标量参数或不透明指针，无结构体按值传递，x64 单一调用约定，因此不存在布局或调用约定风险。

**WinRT 初始化与采集线程由 libobs 核心负责**（`libobs/obs-video.c:1023-1027` 调用 `winrt_initialize()` / `winrt_capture_thread_start()`），插件**不得重复调用**。

### 2. 三种采集模式

| 模式 | 行为 |
|---|---|
| AUTO | 优先 WGC，初始化失败后尝试 BitBlt |
| WGC | 仅 WGC，失败明确报错，不切换 |
| BitBlt | 仅 BitBlt，失败明确报错 |

**任何情况下都不回退到显示器采集。** 降级只发生在初始化失败，不发生在「抓到黑帧」时——黑帧可能只是窗口本身是黑的。

### 3. WGC 是变化驱动的

静态窗口可能长时间不投递新帧（实测：公告页面 5 秒仅 1 帧）。因此**不能用「没收到新帧」判定采集失败**，必须用 `winrt_capture_active()` 判断会话有效性，并保留最后一帧。

## 已踩过的坑（会重复咬人，记在这里）

| 现象 | 原因 | 解法 |
|---|---|---|
| CMake 报「无法识别 C 编译器」，`cl.exe` 明明存在 | 环境里同时有 `HTTP_PROXY`/`http_proxy` 两套变量，MSBuild 构造子进程环境字典时键名冲突（MSB6001） | 清掉小写副本。`tools/build.ps1` 已自动处理 |
| 大量莫名其妙的「未声明标识符」语法错误 | 源码含中文注释，MSVC 默认按 GBK(936) 解码 UTF-8，某些字节吞掉行尾换行 | 编译加 `/utf-8`（已在 CMakeLists 中固定） |
| PowerShell 脚本报「意外的标记 }」 | PS 5.1 默认按 ANSI 读 `.ps1`，UTF-8 中文变乱码后引号失衡 | 所有 `.ps1` 存为 **UTF-8 with BOM** |
| `wprintf` 输出中文到文件全是乱码 | CRT 按当前代码页转换 | `_setmode(_fileno(stdout), _O_U8TEXT)` |
| XLNK1107 无法读取 obs.dll | 把 DLL 当作可链接库传给了链接器 | 用 `INTERFACE IMPORTED` 目标指向现场生成的 `obs.lib` |
| BitBlt 后端创建纹理失败，`gs_texture_create` 返回 NULL | 传了 `&nullptr_ptr`（非 NULL 指针），D3D11 后端因此走 `InitSRD`，用 `pSysMem = NULL` 调 `CreateTexture2D` → `E_INVALIDARG` | 传裸 `NULL`，与原生 `dc-capture.c` 一致 |
| 原版窗口采集的 BitBlt 在本机完全不出画面 | 原生默认走 `gs_texture_create_gdi` + `IDXGISurface1::GetDC`，该路径在本机不可用 | 本插件走「普通纹理 + `gs_texture_set_image`」（等价原生 compat 模式），反而可用。详见 `docs/bitblt-test.md` |

## 许可证

**GPL-2.0-or-later**（见 `LICENSE`）。

原因：BitBlt 后端将改编自 obs-studio 的 `plugins/win-capture/dc-capture.c`。obs-studio 以 GPL-2.0（or any later version）分发（见其 `README.rst` 第 22 行），因此衍生作品必须同协议。

复用范围（提交前需逐项核对并保留出处注释）：

| 来源文件 | 用途 | 方式 |
|---|---|---|
| `libobs-winrt/winrt-capture.h` | WGC 接口声明 | 运行期动态加载，不复制代码 |
| `plugins/win-capture/dc-capture.c` | BitBlt 采集与纹理上传 | **改编**，需保留版权与出处说明 |
| `plugins/win-capture/window-capture.c` | 视频源生命周期结构、属性面板组织 | 参照重写，逻辑独立 |
| `libobs/util/windows/window-helpers.h` | 窗口信息获取 | 调用 obs.dll 导出函数 |

> 注意：obs-studio 的部分源文件（如 `dc-capture.c`、`window-capture.c`）**没有逐文件版权头**，仅有仓库级 `COPYING`。因此改编时需在文件头显式注明来源与协议。

## 文档

| 文件 | 内容 |
|---|---|
| `docs/phase1-research.md` | OBS 33.0.1 源码调研：过滤点、可复用接口、目标窗口实测结构 |
| `docs/architecture.md` | 技术架构、模块划分、状态机、风险清单 |
| `docs/wgc-test-report.md` | 阶段 1 WGC 验证报告（含 HRESULT、帧尺寸、非黑像素占比） |
| `tests/wgc-test.cpp` | 独立 WGC 验证程序（不依赖 OBS，可随时回归） |
| `tests/evidence/` | 阶段 1 验证证据：首帧截图、运行日志 |
| `docs/obs-integration-test.md` | OBS 内集成验证：源加载、定位、帧流入 |
| `docs/audio-test.md` | 音频采集（进程回环）实现与实测 |
| `docs/bitblt-test.md` | BitBlt 后端实机验证与缺陷记录 |
| `docs/enum-match-test.md` | 枚举差异、匹配、同分择优的实测数据 |
| `tests/make-test-scene.py` | 生成 portable 测试场景（`--audio` / `--method`） |
