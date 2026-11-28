# 枚举 / 匹配模块验证记录

**日期**：2026-11-28 19:35
**被测模块**：`src/awc-enum.c`、`src/awc-match.c`
**测试程序**：`tests/enum-test.c`（纯 Win32，不依赖 OBS）
**环境**：游戏运行中（`PlatformProcess.exe` PID 16100），OBS 未参与

---

## 1. 过滤差异实测

| 规则 | 枚举到的窗口数 |
|---|---|
| 原生规则（拒绝 `WS_EX_TOOLWINDOW`） | **5** |
| 本插件（放行 `WS_EX_TOOLWINDOW`） | **14** |
| 差异 | **9 个窗口** |

同一个桌面，仅仅放开一条过滤条件，可见候选从 5 个变成 14 个。这 9 个正是原生采集器"看不见"的那批窗口。

## 2. 目标窗口定位

```
标题="UIPlatform"  类名=Qt5158QWindowToolSaveBits  进程=PlatformProcess.exe
HWND=0x01C31BFC  PID=16100
Style=0x96000000  ExStyle=0x00080080  Vis=1  Iconic=0  Cloaked=0  1537x865
层级判定: OWNED（顶层但带 Owner，与实测的 Unity 主窗口一致）
候选数=1  并列数=1  最佳分=-6  歧义=否
```

三项条件组合后**唯一命中**，无歧义。

## 3. 根因验证（关键）

对同一个 HWND 逐行复刻 OBS 的 `check_window_valid()`：

| 判定路径 | 结果 |
|---|---|
| 原生 `check_window_valid()` 复刻 | **拒绝** |
| 本模块 `awc_window_allowed()` | **通过** |

原生拒绝的唯一原因就是 `ex_styles & WS_EX_TOOLWINDOW`（`0x00080080 & 0x80`）。**这从代码层面实证了"放开这一条过滤即可解决"的假设**，不再只是推断。

## 4. 歧义处理

人为把条件放宽到 `进程名 = *`：

```
候选数=14  并列数=14  歧义=是 → 插件拒绝采集并报歧义，而不是随便取第一个
```

符合需求里「多个匹配窗口必须明确处理歧义」的要求。

## 5. 通配匹配自测

| 模式 | 文本 | 期望 | 结果 |
|---|---|---|---|
| `UIPlatform` | `UIPlatform` | 匹配 | ✅ |
| `uiplatform` | `UIPlatform` | 匹配（大小写不敏感） | ✅ |
| `UI*` | `UIPlatform` | 匹配 | ✅ |
| `*form` | `UIPlatform` | 匹配 | ✅ |
| `UI?latform` | `UIPlatform` | 匹配 | ✅ |
| `UIPlatform` | `UIPlatformX` | 不匹配 | ✅ |
| （空） | 任意 | 匹配（不限制） | ✅ |

**7/7 通过。**

---

## 6. 修复的缺陷（记录在案）

| 缺陷 | 现象 | 原因 | 修复 |
|---|---|---|---|
| `awc_find()` 永远找不到窗口 | 所有查询都返回 `found=false` | 分数"越小越优"，但初值用了 `INT_MIN` 哨兵，`score < best` 恒为假 | 初值改为 `INT_MAX`，以 `ties > 0` 判断是否命中 |

这个 bug 是在第一次跑测试时暴露的——**如果没有独立测试程序，它会一路带进 OBS 里，表现为"源加上了但没画面"，排查成本高得多。**

---

*复现：`build/release/Release/enum-test.exe`（日志见同目录 `enum-test.log`）*
