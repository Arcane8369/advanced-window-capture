# 阶段 1 验证报告：WGC 能否捕获 UIPlatform

**日期**：2026-11-28 18:54
**目的**：在写任何插件代码之前，先确认 `Windows.Graphics.Capture` 能否捕获终末地的 `UIPlatform` 窗口，且画面不是黑帧。
**结论**：**可以捕获，画面正常。整个技术路线的最大未知数已消除。**

---

## 1. 测试环境

| 项 | 值 |
|---|---|
| 操作系统 | Windows 11（10.0.26300） |
| 显示器缩放 | **125%**（由尺寸比对推得，见 §4.3） |
| OBS | 33.0.1（Steam 版，运行中，未参与本测试） |
| 编译器 | MSVC 14.52.37025（VS Community 2026） |
| Windows SDK | `E:\Windows Kits\10` — 10.0.26100.0 |
| 测试程序 | `test/wgc-test.cpp`（197 KB，`/MT` 静态链接） |
| 游戏状态 | 运行中，游戏窗口窗口化 |

> 注：游戏在本次会话中重启过，`PlatformProcess.exe` 的 PID 由 **12532 → 16100**，HWND 由 `0x5D14DA` → `0x01C31BFC`。本次测试全部按「类名 + 标题」动态查找，未使用任何硬编码值。

---

## 2. 逐项测试记录

### 2.1 窗口枚举结果

按类名 `Qt5158QWindowToolSaveBits` + 标题 `UIPlatform` 遍历 `EnumWindows`，命中 1 个窗口：

| 属性 | 值 | 与上次（重启前）对比 |
|---|---|---|
| HWND | `0x01C31BFC` | 变了（`0x5D14DA`） |
| PID | 16100 | 变了（12532） |
| 进程 | `PlatformProcess.exe` | 不变 |
| 类名 | `Qt5158QWindowToolSaveBits` | **不变** |
| 标题 | `UIPlatform` | **不变** |
| Style | `0x96000000` | 不变 |
| ExStyle | `0x00080080` | 不变（含 `WS_EX_TOOLWINDOW`） |
| Visible | `true` | 不变 |
| Iconic | `false` | 不变 |
| **Cloaked** | **0** | 不变（DWM 正常合成） |
| WindowRect | `238,196 1537x865` | 变了（游戏窗口化后位置/尺寸不同） |
| ClientRect | `1536x864` | 同上 |
| GW_OWNER | `0x000E1132` | 变了，仍指向 `Endfield.exe` 的 `UnityWndClass` |
| GetParent | `0x000E1132` | **与 Owner 相同**，再次印证不可用 `GetParent` 判层级 |

**结论**：进程名 + 类名 + 标题三项在游戏重启后完全稳定，是可靠的匹配依据。尺寸和位置会随窗口模式变化，不能作为匹配条件。

### 2.2 WGC 初始化结果

| 步骤 | 结果 | HRESULT |
|---|---|---|
| `D3D11CreateDevice`（硬件） | 成功 | S_OK |
| `CreateDirect3D11DeviceFromDXGIDevice` | 成功 | S_OK |
| **`IGraphicsCaptureItemInterop::CreateForWindow`** | **成功** | **S_OK** |
| `Direct3D11CaptureFramePool::CreateFreeThreaded` | 成功 | S_OK |
| `CreateCaptureSession` | 成功 | S_OK |
| `IsBorderRequired(false)` | 成功（Win11 支持） | S_OK |
| `StartCapture` | 成功 | S_OK |

**没有出现任何失败路径，因此没有 HRESULT 错误需要记录。**

这一项是整个项目的关键：`CreateForWindow` 对「跨进程 Owner 的 `WS_EX_TOOLWINDOW` 顶层窗口」返回 `S_OK`，说明 **OBS 的 `libobs-winrt` 也能成功初始化**（它内部走的就是同一个调用，`winrt-capture.cpp:246`）。

### 2.3 捕获帧尺寸

| 项 | 值 |
|---|---|
| `GraphicsCaptureItem::Size()` | **1921 × 1081** |
| `GetWindowRect` 报告 | 1537 × 865 |
| 比值 | 1.2500 / 1.2497 → **显示器 125% 缩放** |

测试程序没有 DPI 感知清单，所以 `GetWindowRect` 返回的是**虚拟化坐标**，而 WGC 返回的是**物理像素**。插件在 OBS 里跑时同理：源的宽高会以物理像素为准（`winrt_capture_width/height`）。

### 2.4 实际帧内容

| 项 | 值 |
|---|---|
| 等待时长 | 5 秒 |
| 收到帧数 | **1**（`frame_count=1`） |
| 非黑像素占比 | **73.54%** |
| 首帧文件 | `test/build/wgc-frame.png`（429 KB） |
| 目视确认 | **终末地「活动公告」页面**，含顶部三标签（活动公告/游戏公告/资讯速报）、左侧日期列表、右侧公告正文，文字清晰完整，无黑块、无花屏、无区域缺失 |

**不是黑帧，不是部分区域缺失，是完整的窗口合成画面。**

### 2.5 失败原因

无。所有环节均成功。

---

## 3. 结论

1. **WGC 完全可用**，`CreateForWindow` 对目标窗口返回 `S_OK`，采集尺寸 1921×1081，首帧非黑像素 73.54%，画面为完整的活动公告页面。
2. **插件主路径确定为 WGC**，通过动态加载 OBS 自带的 `libobs-winrt.dll` 复用其实现，不需要自己写 C++/WinRT 代码。
3. **匹配依据确认为「进程名 + 类名 + 标题」三项**，游戏重启后三项全部稳定，PID/HWND/尺寸/位置全部可变。
4. OBS 原生采集失败的原因**仅在于枚举阶段的 `WS_EX_TOOLWINDOW` 过滤**，不在采集能力层面 —— 这验证了「放开过滤即可采集」这个核心假设。

---

## 4. 顺带发现的两个实现要点

### 4.1 WGC 是「变化驱动」的

5 秒只收到 **1 帧**，因为窗口是静态的（没有动画、没有滚动）。WGC 只在窗口内容变化时投递帧。

**对插件的影响**：`video_tick` 里**不能**用「本帧没收到新帧」来判定采集失败，否则静态页面会被误判成断流。必须用 `winrt_capture_active()` 判断采集是否仍然有效。OBS 的做法正是如此（`window-capture.c:787`），我们要照做。

### 4.2 捕获画面包含窗口边框外的黑色区域

测试用的是整窗采集（`client_area = false`）。截图里窗口圆角之外是黑色，因为窗口本身是 1537×865 而 WGC 给的是 1921×1081 整块。

**对插件的影响**：默认应当开启「客户端区域」（`client_area = true`），与 OBS 原生的默认值一致（`wc_defaults` 里 `client_area` 默认 `true`），这样用户看到的就是无边框画面。

---

## 5. 遗留风险

| # | 风险 | 状态 |
|---|---|---|
| R1 | WGC 无法捕获 Tool Window | ✅ **已排除** |
| R2 | 抓到黑帧 | ✅ **已排除**（73.54% 非黑） |
| R3 | WGC 实现需要自写 C++/WinRT，与 OBS ABI 冲突 | ✅ **已规避**（走 `libobs-winrt.dll` 动态加载） |
| R4 | 窗口模式切换（全屏 ↔ 窗口化）后采集失效 | ⏳ 待阶段 3 验证 |
| R5 | 长时间运行稳定性 | ⏳ 待阶段 3 验证 |
| R6 | 非 125% 缩放 / 多显示器下尺寸错位 | ⏳ 待阶段 3 验证 |

---

*测试程序与日志：`test/wgc-test.cpp`、`test/build/wgc-test.log`、`test/build/wgc-frame.png`*
*复现命令：先确保游戏运行且 UIPlatform 可见，然后运行 `test/build/wgc-test.exe`*
