# OBS 集成验证记录（第一个测试版）

**日期**：2026-11-28 19:36
**插件版本**：0.1.0（`awc-window-capture.dll`，162 KB）
**OBS**：33.0.1 Steam 版（`D:\Program Files (x86)\Steam\steamapps\common\OBS Studio`）
**游戏**：终末地运行中，`UIPlatform` HWND=0x01C31BFC / PID=16100

---

## 验证方法

为了不干扰用户正在使用的 OBS 配置，测试使用 **portable 模式**把整个配置目录隔离到
`<OBS>/config`，并注入一个只含本插件的场景集合 `awc-test`：

- 源类型：`awc_window_capture`
- 预设匹配：`PlatformProcess.exe` / `Qt5158QWindowToolSaveBits` / `UIPlatform`
- 采集方式：自动（= 优先 WGC）

测试结束后整个 `config` 目录已删除，用户配置零影响。

启动命令：

```
obs64.exe --portable --multi --no-splash --disable-shutdown-check --collection awc-test
```

---

## 验证结果

OBS 日志（节选）：

```
19:36:48.108: [awc] Advanced Window Capture 已加载（libobs 33.0.1）
19:36:48.108: [awc] 采集后端: WGC=可用, BitBlt=可用
19:36:48.757: [awc] 定位到窗口 HWND=0x01C31BFC exe=PlatformProcess.exe title=UIPlatform
19:36:48.757: [awc] 设置更新: exe=PlatformProcess.exe class=Qt5158QWindowToolSaveBits title=UIPlatform method=0 tool_window=1
19:36:48.926: [awc] 采集已建立: WGC, HWND=0x01C31BFC, 0x0
19:36:48.967: [awc] 采集尺寸更新: 1921x1081
```

| 环节 | 结论 | 判定依据 |
|---|---|---|
| 插件加载 | ✅ | 模块出现在 Loaded Modules，无 warn/error |
| **WGC 运行期可用** | ✅ | `os_dlopen("libobs-winrt")` 成功，10 个导出全部解析，`winrt_capture_supported()` 返回真 |
| 源注册 | ✅ | 场景集合中的 `awc_window_capture` 被成功创建，`update()` 被调用 |
| 窗口定位 | ✅ | 三项匹配唯一命中，HWND 正确 |
| WGC 会话建立 | ✅ | `winrt_capture_init_window` 返回非空 |
| **帧真的进来了** | ✅ | 采集尺寸由 `0x0` 变为 **1921×1081** —— 该值取自 WGC 纹理，只有首帧到达并处理后才会非零 |
| 崩溃 | ✅ 无 | `crashes/` 目录为空 |

**关于 1921×1081**：与阶段 1 独立测试得到的尺寸完全一致（显示器 125% 缩放下的物理像素）。
两个完全不同的进程、两条不同的调用路径，得到同一个数字——这交叉验证了采集链路正确。

---

## 尚未验证（需要界面观察）

| 项 | 说明 |
|---|---|
| **画面目视确认** | 日志只能证明"帧流入了 OBS"，不能证明"渲染出来是活动公告页"。需要在 OBS 预览里用眼睛看 |
| 属性面板布局 | 窗口列表、三个文本框、状态区是否正常显示 |
| 窗口重建后重定位 | 关闭再打开游戏内页面 |
| 窗口模式切换 | 全屏 ↔ 窗口化 |
| BitBlt 后端 | 本次只走了 AUTO→WGC 路径 |
| 长时间稳定性 | 需持续跑一段时间观察内存与句柄 |

---

## 排查提示

如果属性面板里**看不到 UIPlatform**，按顺序检查：

1. 游戏内是否真的打开了网页页面（窗口必须是可见状态，`IsWindowVisible` 为真）
2. 「包含工具窗口」是否勾选（默认勾选）
3. 游戏进程是否还在（`PlatformProcess.exe`）

日志关键字：

| 日志 | 含义 |
|---|---|
| `定位到窗口 HWND=...` | 匹配成功 |
| `未找到匹配窗口: exe=... 候选=N` | 三项条件没有命中，日志里会打出实际使用的条件 |
| `匹配歧义: N 个窗口同分` | 有多个同等窗口，插件拒绝采集（防止抓错） |
| `采集初始化失败（method=M, 第 N 次）` | 后端建立失败，建议切到 BitBlt 再试 |
| `采集尺寸更新: WxH` | 正常，帧在流动 |

---

## 实机反馈（用户确认，2026-11-28）

在真实 OBS 实例中添加源后**画面正常**，无需任何手工调整。

同时发现一个此前未知的窗口事实：

> 游戏内存在**两个标题都为 `UIPlatform`** 的窗口，但创建进程不同：
> - `PlatformProcess.exe` → 游戏内 Web UI（公告、活动、小游戏）
> - `Endfield.exe` → 账号登录/管理窗口

两者类名、标题一致，**仅进程名不同**。实测结论：只要 `进程名` 留空（默认值），两个窗口都能被正常采集；一旦手工填成 `PlatformProcess.exe`，登录窗口就匹配不到。

### 对匹配策略的含义

1. 默认 `match_exe` 为空（通配）是正确选择，不要改成硬编码 `PlatformProcess.exe`。
2. 但如果两个窗口**同时存在且同时可见**，当前实现会因"同分并列"判定歧义而拒绝采集（`匹配歧义: N 个窗口同分`）。实际使用中通常只有一个处于可见状态，所以暂未触发。
3. 待办：歧义场景下增加**确定性 tie-break**（例如优先取前台/可见/面积最大的窗口），而不是直接拒绝。在实现之前，用户可通过手工填写进程名来消歧。

---

*原始日志：`docs/evidence/obs-integration-193710.log`*
