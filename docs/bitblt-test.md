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

> **用户实机补充（2026-11-28）**：这台机器上**不装本插件、用 OBS 原版窗口采集的 BitBlt 模式也无法工作**。
> 也就是说问题不在「这个窗口」，而在原生默认的 GDI 抓取路径。

原生 `dc-capture.c` 有两条完全不同的路径：

| 路径 | 纹理 | 写帧方式 |
|---|---|---|
| 默认（`compatibility=false`） | `gs_texture_create_gdi`，GDI 兼容 DXGI 纹理 | `gs_texture_get_dc` → `IDXGISurface1::GetDC` → BitBlt → `gs_texture_release_dc` |
| compatibility 模式 | `gs_texture_create`（`GS_DYNAMIC`，普通纹理） | BitBlt 到 DIB → `gs_texture_set_image` |

本插件用的就是**第二条**（普通纹理 + `gs_texture_set_image`），因此：
**原生默认路径在这台机器上失效，而本插件的 BitBlt 后端反而可用。**

这带来两个结论：

1. 原版 BitBlt 不可用**不能**用来说明「这个窗口不支持 GDI 抓取」——窗口是好的，是路径问题。
2. 本插件的 BitBlt 有独立价值：在原生 BitBlt 完全失效的机器上仍然能出画面。
   但它依然是兜底方案，默认走 WGC（更稳、不受遮挡影响、性能更好）。

- 目前 BitBlt 后端统一用 `GS_DYNAMIC` 动态纹理（相当于原生 compatibility 分支）。
  若将来需要更高性能，可引入 `gs_texture_create_gdi` 路径，但**在本机已验证该路径不可用**，
  所以不做这个优化。
- BitBlt 抓的是**客户区**，与原生一致；窗口被其他窗口遮挡时抓到的可能是遮挡内容，
  这是 GDI 抓取的固有限制（WGC 不受影响）。
- 未测试：窗口最小化、跨 DPI 移动、长时间运行。WGC 仍是推荐路径，BitBlt 定位为兜底。

---

*复现场景生成：`python tests/make-test-scene.py <场景>.json --method bitblt`*
