# 音频采集（进程回环）验证记录

日期：2026-11-28
版本：含 `src/awc-audio.cpp` 的构建（190 KB）

---

## 一、为什么不能复用原生音频

原生窗口采集自身不采音频，它把音频委托给私有源 `wasapi_process_output_capture`，
只传一个 `"title:class:exe"` 字符串（`plugins/win-capture/audio-helpers.c:42`）。

那个源在 `plugins/win-wasapi/win-wasapi.cpp:860` 用 `ms_find_window()` 反查窗口：

```cpp
hwnd = ms_find_window(INCLUDE_MINIMIZED, priority, window_class, title, executable);
if (!hwnd) throw "Failed to find window";
```

而 `ms_find_window` 走的是同一个 `check_window_valid()`，同样拒绝 `WS_EX_TOOLWINDOW`。
**所以原生「捕获音频」对 UIPlatform 这类工具窗口必然失败，且无法通过配置绕过。**

## 二、本插件的做法

绕开窗口枚举，直接按 **PID** 做 WASAPI 进程回环：

```
ActivateAudioInterfaceAsync(
    VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK,
    IID_IAudioClient,
    AUDIOCLIENT_ACTIVATION_PARAMS {
        ActivationType      = PROCESS_LOOPBACK,
        TargetProcessId     = <目标窗口所属进程>,
        ProcessLoopbackMode = INCLUDE_TARGET_PROCESS_TREE
    })
```

- PID 来自 `GetWindowThreadProcessId(已匹配的 HWND)`，与视频使用同一个窗口
- 语义与原生一致：采的是「目标窗口所属进程 + 其子进程」的声音
- 输出格式直接对齐 `obs_get_audio_info()`（默认 48 kHz / 立体声 / float32），无需重采样
- 音频输出到源自身（`OBS_SOURCE_AUDIO` 标志），因此 OBS 混音器里看到的就是这个采集源
- 独立线程运行；目标进程退出、设备失效时自动重建会话（2 秒间隔）

窗口所属进程一旦变化（窗口重建 / 换到另一个 UIPlatform），音频会话随之重建。

## 三、实测数据

### 场景 A：目标窗口 UIPlatform（PlatformProcess.exe，PID 16100）

```
[awc] 定位到窗口 HWND=0x014F17F4 exe=PlatformProcess.exe title=UIPlatform
[awc-audio] 启动进程回环: pid=16100
[awc-audio] 进程回环已建立: pid=16100, 48000 Hz, 2 声道, 缓冲 5s
[awc-audio] 运行中: 累计 240000 帧, 当前峰值 0.0000
[awc-audio] 运行中: 累计 480000 帧, 当前峰值 0.0000
```

- **会话建立成功**，5 秒恰好 240000 帧 = 48000 Hz，说明按实时速率稳定供帧
- **峰值恒为 0** → 该进程此刻没有输出任何声音

### 场景 B：对照组，游戏主窗口（Endfield.exe，PID 44676）

为了排除「引擎抓不到声音」的可能，把匹配条件临时改成 `class=UnityWndClass`，
采集正在放声音的游戏主进程：

```
[awc] 定位到窗口 HWND=0x000E1132 exe=Endfield.exe title=Endfield
[awc-audio] 进程回环已建立: pid=44676, 48000 Hz, 2 声道, 缓冲 5s
[awc-audio] 已收到有声数据: 首帧峰值 0.033（480 帧）
[awc-audio] 运行中: 累计 239040 帧, 当前峰值 0.0681
[awc-audio] 运行中: 累计 479520 帧, 当前峰值 0.0292
```

**结论：采集链路本身正确**，能抓到真实波形。场景 A 的静音是目标进程真的没发声，
不是实现问题。

## 四、由此得到的两个事实

1. `PlatformProcess.exe` 承载的 Web UI（公告页）**不播放音频**。
   如果后续发现某个网页活动/小游戏有声音，用同一套逻辑应当能采到，无需改代码。
2. 账号登录窗口由 `Endfield.exe` 创建，属于**整个游戏进程**的声音。
   采它等于采游戏全局音频——这与原生窗口采集的语义一致（原生也是按 exe 走进程回环）。

## 五、使用方式

属性面板新增 **「捕获音频（进程回环）」**，默认关闭（与原生一致）。

启用后：
- 源会出现在混音器里，可直接调音量、加滤镜、设置监听
- 与视频使用同一条匹配结果，不需要单独选窗口

## 六、已知限制

| 项 | 说明 |
|---|---|
| 进程树语义 | 采的是进程及其子进程，无法只取某个窗口的声音（Windows 限制） |
| 静音 ≠ 失败 | 峰值 0 只代表目标进程没发声，会话仍正常；日志每 5 秒打印累计帧数供判断 |
| 缓冲 | 5 秒（与原生相同），首次出声可能有极短延迟 |
| 独占模式 | 与原生一致，走共享模式回环，不影响游戏本身音频输出 |

## 七、回归方式

```powershell
# 1. 构建并安装（OBS 33 插件包布局）
.\tools\build.ps1 -Preset release
cmake --install build/release --config Release --prefix "C:/ProgramData"
# → C:\ProgramData\obs-studio\plugins\awc-window-capture\

# 2. 生成场景（音频开关加 --audio）
python tests\make-test-scene.py "<OBS>\config\obs-studio\basic\scenes\awc-test.json" --audio

# 3. portable 启动并看日志
obs64.exe --portable --multi --collection awc-test
# 关键字：[awc-audio]
```

> portable 模式只加载 `<OBS>\plugins\<插件>`，不读 `C:\ProgramData`。
> 用 portable 验证时，把插件包同时复制一份到 `<OBS>\plugins\` 即可。
