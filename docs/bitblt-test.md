# BitBlt 后端实机验证记录

日期：2026-11-28
环境：OBS 33.0.1（Steam）/ Windows 11 / 显示器 125% 缩放
方法：portable 模式隔离配置，场景内只放一个 Advanced Window Capture 源，`method = BitBlt`

---

## 一、先修掉一个真实缺陷

首次实机运行直接失败：

```
[awc] 定位到窗口 HWND=0x014A182A exe=PlatformProcess.exe title=UIPlatform
[awc] BitBlt: gs_texture_create 失败 (1921x1081, flags=0x2)
[awc] 采集初始化失败（method=2, 第 1 次）
```

原因是我最初这样写：

```c
const uint8_t *init_data = NULL;
dc->tex = gs_texture_create(w, h, GS_BGRA, 1, &init_data, flags);
```

看着像"传空数据"，实际传的是**非 NULL 的指针**（指向一个 NULL 指针）。
D3D11 后端只判断 `if (data)`，于是走了 `InitSRD()`，用 `pSysMem = NULL` 去调
`CreateTexture2D`，必然返回 `E_INVALIDARG`，最终表现为 `gs_texture_create` 返回 NULL。

对照原生 `plugins/win-capture/dc-capture.c:9` 才发现它传的是裸 `NULL`：

```c
capture->texture = gs_texture_create(capture->width, capture->height, GS_BGRA, 1, NULL, GS_DYNAMIC);
```

改成 `NULL` 后立刻正常。**这是一处只有实机才会暴露的坑，光看代码很容易漏。**

## 二、第二个问题：首帧可能刚好是黑的

修好纹理后第一次成功，但诊断结果是全黑：

```
[awc] BitBlt 画面诊断: 1921x1081, 抽样 32776 点, 非黑像素 0.00%
```

复查发现那次窗口刚重建（HWND 变了），页面还在加载。再跑一次就是 73.86%。
也就是说**单次探测会把"加载中的黑帧"误判成"不支持 BitBlt"**。

改为最多探测 3 次（第 1 / 31 / 91 次 capture），取最大值，采到内容或探满 3 次才定论。

## 三、最终结果：通过

```
[awc] 定位到窗口 HWND=0x018111CC exe=PlatformProcess.exe title=UIPlatform
[awc] 采集已建立: BitBlt, HWND=0x018111CC, 1921x1081
[awc] BitBlt 画面诊断: 1921x1081, 抽样 32776 点, 非黑像素 74.81%（探测 1 次）
```

| 项 | WGC（阶段 1） | BitBlt（本次） |
|---|---|---|
| 采集尺寸 | 1921×1081 | 1921×1081 |
| 非黑像素 | 73.54% | 74.81%（另一次 73.86%） |
| 帧率/内容 | 变化驱动 | 每 tick 主动抓取 |

两条完全不同的取图路径给出几乎相同的非黑比例，可以确认 **BitBlt 也拿到了真实画面**，
不是黑屏、不是花屏。对 UIPlatform 这种 Qt 窗口，BitBlt 是可行的备用方案。

## 四、诊断信息如何用

属性面板「采集状态」在 BitBlt 模式下会追加一项：

- `非黑像素 XX.X%` —— 正常采到内容
- `BitBlt 画面全黑（该窗口可能不支持 GDI 抓取，建议改用 WGC）` —— 探测 3 次仍全黑

日志对应 `[awc] BitBlt 画面诊断:` 一行，含抽样点数与探测次数。

## 五、遗留说明

> **用户实机补充（2026-11-28）**：原版窗口采集的 BitBlt 模式在这台机器上同样无法正常工作。
> 说明这类窗口的 GDI 抓取本身就不稳定，**BitBlt 只作兜底，默认仍用 WGC**。
> 本次验证能抓到画面（74.8%）属于"恰好可用"，不应作为可靠性承诺。

- 目前 BitBlt 后端统一用 `GS_DYNAMIC` 动态纹理（相当于原生 compatibility 分支）。
  原生默认分支用 `gs_texture_create_gdi` + 显存直写，性能更好，后续可优化。
- BitBlt 抓的是**客户区**，与原生一致；窗口被其他窗口遮挡时抓到的可能是遮挡内容，
  这是 GDI 抓取的固有限制（WGC 不受影响）。
- 未测试：窗口最小化、跨 DPI 移动、长时间运行。WGC 仍是推荐路径，BitBlt 定位为兜底。

---

*复现场景生成：`python tests/make-test-scene.py <场景>.json --method bitblt`*
