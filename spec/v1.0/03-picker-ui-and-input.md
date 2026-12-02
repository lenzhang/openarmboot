# OpenMultiBoot Specification 03 · Graphical Picker UI & Multi-Modal Input

> **规范编号**: OMB-SPEC-003 · **版本**: v1.0 · **状态**: Standard Draft  
> **关键词约定**: 本文档中的 `MUST`、`MUST NOT`、`REQUIRED`、`SHOULD`、`SHOULD NOT`、`MAY` 均按 [RFC 2119](https://www.rfc-editor.org/rfc/rfc2119) 解释。

---

## 1. 概述 (Overview)

面向平板、掌机与移动 PC 的多系统引导器必须在缺乏外部显示器或串口控制台的场景下提供直观、无闪烁、高可靠的人机交互界面。本规范规定图形启动选择器（Graphical Picker）的渲染约束、视觉布局模型、多模态输入映射、倒计时与静默快启机制，以及外设移交给操作系统前的强制卸载协议。

---

## 2. 帧缓冲与渲染约束 (Framebuffer & Rendering Constraints)

### 2.1 GOP 模式与像素格式

- 图形选择器 `MUST` 使用当前激活的线性 UEFI Graphics Output Protocol（GOP）帧缓冲模式，严格校验 `FrameBufferBase`、`FrameBufferSize`、`HorizontalResolution`、`VerticalResolution` 及 `PixelsPerScanLine`。
- 扫描行跨距（Stride）`MUST` 按 `PixelsPerScanLine * 4` 字节计算（不得假设 `PixelsPerScanLine == HorizontalResolution`）。
- 对于标准 `PixelBlueGreenRedReserved8BitPerColor`（BGRX）模式，渲染器写入顺序 `MUST` 为 `B, G, R, 0xFF`。
- 若 GOP 不可用、分辨率超出安全上限（`1..32768`）或非线性像素格式，固件 `MUST` 无缝降级至纯文本回退菜单，不得崩溃或黑屏卡死。

### 2.2 零浮点与零动态分配原则 (Freestanding Safety)

- 针对 AArch64 固件（典型编译参数 `-mno-implicit-float -mgeneral-regs-only`），核心渲染逻辑 `MUST NOT` 依赖浮点/SIMD（FP/NEON）指令，所有几何缩放、混合与双线性采样 `MUST` 采用 64 位整数定点运算实现。
- 帧渲染循环与状态更新 `MUST NOT` 执行动态堆内存分配（Zero Heap Allocation），以杜绝 UEFI 内存池碎片或内存耗尽风险。
- 渲染器 `SHOULD` 实现**脏矩形局部重绘（Dirty-Rect Partial Repaint）**：
  - 首次绘制与进入/退出子菜单时重绘全屏；
  - 焦点切换时仅重绘受影响的卡片区域；
  - 倒计时刷新时仅重绘底部倒计时进度条与数字区域。

---

## 3. 视觉布局与 HiDPI 缩放标准 (Layout & HiDPI Scaling)

### 3.1 逻辑坐标网格与缩放

- 规范采用 **1600 × 1068** 作为标准逻辑设计网格，以纯黑 `#000000` 为背景画布（兼顾 OLED 省电与向 OS 过渡时的零闪白无缝黑屏交接）。
- 当实际面板分辨率高于设计网格（如 `3200 × 2136` 2× HiDPI）时，渲染器 `MUST` 按最大等比整数/定点比例居中缩放；宽高比不完全一致的屏幕 `MUST` 使用纯黑信箱（Letterbox）填充，不得拉伸变形。

### 3.2 主视图元素布局

```text
+----------------------------------------------------------------------+
|                             #000000 Canvas                           |
|                                                                      |
|       +----------+   +----------+   +----------+   +----------+      |
|       | [macOS]  |   |[Android] |   | [Ubuntu] |   | [Options]|      |
|       | (Focus)  |   |          |   |          |   |          |      |
|       +----------+   +----------+   +----------+   +----------+      |
|                                                                      |
|                             [ 6 ]                                    |
|                  ==========================                          |
|            方向键 / 音量键 选择 · 回车 / 电源键 确认                    |
+----------------------------------------------------------------------+
```

- **动态磁贴发现**：主横排居中展示当前已检测到的有效操作系统（如 macOS、Android/HyperOS、Linux/Ubuntu、Windows ARM64），且**始终**包含末尾的 `Options`（选项）磁贴。未检测到有效载荷的系统（例如未发现 `bootmgfw.efi` 的 Windows）`MUST NOT` 显示空磁贴。
- **焦点高亮**：选中项使用圆角高对比度焦点框（参考色：背景 `#1C1C1E`、1 px 描边 `#3A3A3C`、文字 `#F5F5F7`）；未选中项直接置于纯黑画布上（文字 `#8E8E93`），确保强光与低亮度下均具备清晰辨识度。
- **选项子菜单（Options Submenu）**：`MUST` 至少包含当前配置支持的以下动作：`Fastboot`、`Tools`（内含 Maintenance OS 与 UEFI Shell）、`Shutdown`（关机）、`Restart`（重启）与 `Back`（返回）。若 `Tools` 下无可用项，固件 `SHOULD` 自动隐藏该项。
- **默认焦点优先级**：
  1. 若存在有效的预启动 Decision Record（见 [Spec 02 §3.3](02-boot-control-and-health-guard.md#33-预启动选择器决策顺序-pre-os-selector-decision-order)），优先聚焦其指定的 OS；
  2. 否则聚焦 `multiboot.toml` 的 `boot.default`；
  3. 若默认项当前不可用，按已检测到的首个有效 OS 聚焦；
  4. 若没有任何已检测到的 OS，聚焦于 `Options` 并停止倒计时，无限等待用户输入。

---

## 4. 倒计时与静默快启 (Countdown & Silent Fast-Boot)

| `boot.timeout` 取值 | 行为规范 |
| --- | --- |
| `< 0`（如 `-1`） | 禁用倒计时，无限等待用户输入（需确认存在物理输入设备；无输入设备时回退安全默认）。 |
| `0` | **静默快启（Silent Fast-Boot）**：若验证后的目标无需确认且未按住中断键，立即跳过图形界面直接启动，实现零额外延迟。 |
| `> 0` | 启动倒计时。图形选择器 `SHOULD` 将可见数字上限钳制为个位数（`1..9` 秒）并同步绘制 1 px 线性进度条。 |

- **单调时钟计时**：倒计时 `MUST` 使用架构单调硬件计数器（如 ARM `CNTVCT_EL0` / `CNTFRQ_EL0`）累加真实耗时（含帧绘制耗时），而非仅累计固定 `Stall` 次数。
- **首键即停**：接收到任意一个已映射的导航/确认/返回输入事件时，倒计时 `MUST` 在本会话内永久取消。
- **到期单次分发**：倒计时归零后仅触发一次启动动作，不得重复派发。

---

## 5. 多模态输入规范 (Multi-Modal Input Mapping)

### 5.1 标准逻辑事件集

引导器内部 `MUST` 将所有物理输入源统一归约为六个逻辑事件：`TICK`、`PREVIOUS`、`NEXT`、`CONFIRM`、`BACK`、`IGNORE`。

| 输入设备 | `PREVIOUS`（上一项） | `NEXT`（下一项） | `CONFIRM`（确认） | `BACK`（返回 / 高级菜单） |
| --- | --- | --- | --- | --- |
| **硬件按键（平板/手机）** | `Volume Up` | `Volume Down` | `Power`（短按） | — |
| **USB HID / Pogo 键盘** | `Left` / `Up` | `Right` / `Down` | `Enter` / `Space` | `Esc` / `Backspace` |
| **触摸屏（绝对指针）** | 轻触目标磁贴聚焦 / 向右滑动 | 轻触目标磁贴聚焦 / 向左滑动 | 双击或轻触已聚焦磁贴 | 轻触子菜单“返回”按钮 |

- **从主视图按 `BACK` (`Esc` / `Backspace`)**：`MUST` 打开完整文本/诊断配置菜单（用于选择诊断项、回滚项或查看日志），并停止倒计时。
- **从子菜单按 `BACK`**：返回主选择器视图。
- **防连发过滤**：跨视图切换（例如刚进入 `Options` 子菜单）时，适配器 `MUST` 过滤残余的重复 `CONFIRM` 键击，防止误触发子菜单首项。
- **组合急停快捷键（Pre-OS Recovery Chords）**：
  - 上电按住 `Vol-Down` -> 直接进入 Fastboot / 平台恢复模式；
  - 上电按住 `Vol-Up` -> 触发预启动 OS 翻转逃生（Android ↔ Primary OS，Linux → Primary OS）。

### 5.2 外设总线强制交接卸载协议 (Mandatory Peripheral Teardown)

对于由 UEFI 引导器主动接管的专有外设驱动（例如通过 I2C/SPI 驱动的 Pogo 磁吸键盘、触控芯片），在退出选择器并跳转至目标操作系统前，引导器 `MUST` 执行完整的板级卸载回调序列：

1. 清空待处理输入队列；
2. 屏蔽外设中断（IRQ Masking）；
3. 将控制器置于低功耗休眠或硬件复位态（Sleep / Reset）；
4. 释放 I2C/SPI/GPIO 总线所有权。

**安全约束**：若任一强制（Mandatory）卸载回调返回失败，引导器 `MUST` 清除待执行动作并中止向 OS 的交接（防止未释放的中断或脏总线状态导致目标操作系统内核驱动挂起或崩溃）。

---

## 6. 可访问性与国际化 (Accessibility & Localization)

- 字体位图与标签掩码 `SHOULD` 支持 ASCII 与常用双语提示（例如中/英操作引导语），并在编译期烘焙为带 8 位 Alpha 通道的静态常量数组（无运行时字库解析器）。
- 视觉信息不得仅依赖色彩传达：选中焦点 `MUST` 同时具备边框描边与背景填充双重差异；错误警示横幅 `MUST` 同时输出至 GOP 帧缓冲与 UEFI 串口/控制台日志。
- 图标资源 `MUST` 与代码解耦：公开开源构建默认使用几何矢量/中性图标；品牌定制图标仅作为可选构建期外部目录注入（`--icon-dir`），不得将受商标保护的第三方专有图标提交至公共仓库。
