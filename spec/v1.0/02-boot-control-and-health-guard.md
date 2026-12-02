# OpenMultiBoot Specification 02 · Boot Control ABI & Anti-Bootloop Health Guard

> **规范编号**: OMB-SPEC-002 · **版本**: v1.0 · **状态**: Standard Draft  
> **关键词约定**: 本文档中的 `MUST`、`MUST NOT`、`REQUIRED`、`SHOULD`、`SHOULD NOT`、`MAY` 均按 [RFC 2119](https://www.rfc-editor.org/rfc/rfc2119) 解释。

---

## 1. 设计目标 (Objectives)

多操作系统设备面临两个经典的可靠性难题：
1. **跨系统切换竞态与残留**：从 OS A 切换到 OS B 后，如何确保“一次性启动”严格生效一次且不陷入死循环，同时允许“永久默认系统”稳定持久？
2. **实验系统死循环与夜间耗电变砖**：持久化操作系统内核更新或驱动故障若在早期崩溃/卡死并不断重启，设备将在无人值守时持续循环启动直至电池彻底过放。

本规范定义：
- **抽象启动控制 ABI（Boot Control ABI）**及其两种标准存储编码（PMIC SDAM v2 单字节线协议 + 通用 64 字节跨平台控制块）；
- **预启动 + 系统内双层防死循环健康守卫（Anti-Bootloop Health Guard）**的严格有限状态机（FSM）。

所有状态迁移均已在 [`tools/bootctl_sim.py`](../../tools/bootctl_sim.py) 中提供可执行参考实现，并在 [`tests/test_conformance_v1.py`](../../tests/test_conformance_v1.py) 中进行全状态空间自动化验证。

---

## 2. 启动控制 ABI (Boot Control ABI)

### 2.1 核心抽象语义

启动控制存储抽象为一对正交字段：

- **`ONCE`（一次性覆盖目标）**：仅对**下一次启动**有效。
  - **唯一清除者原则**：只有预启动选择器（Pre-OS Selector / 引导器启动决策点）在真正跳转到目标 OS 之前，**原子消费** `ONCE`（将其写回 `NONE` 并完成回读验证）。
  - 若消费写入或回读校验失败，选择器 `MUST` 放弃跳转至一次性目标并回落到安全默认路径（防止无限重复执行一次性跳转）。
- **`DEFAULT`（持久默认目标）**：跨重启持久保留，直至某个合法写入者显式修改或执行 `reset`。
- **优先级**：若 `ONCE != NONE`，本次启动目标为 `ONCE`（覆盖 `DEFAULT`），同时 `DEFAULT` 在存储中原样保留；否则本次启动目标为 `DEFAULT`。
- **所有权与外来值拒写原则（Foreign-Value Refusal）**：
  - 任何写入者在写入前 `MUST` 先读取当前存储单元。
  - 若当前内容既非初始空白态（`0x00` / 全零）也不携带本规范认可的魔数（Magic），则判定为**外来所有权（Foreign）**。
  - 面对外来值：所有写入者 `MUST` 拒绝写入（CLI 返回退出码 `3`）；选择器 `MUST` 不修改该单元，并以 Fail-Safe 策略启动安全默认系统。
- **读回校验原则（Read-Back Verification）**：每次写入后，写入者 `MUST` 立即回读同一单元并比对期望值；不匹配时 `MUST` 报错并中止后续自动重启。

### 2.2 可插拔后端矩阵 (Pluggable Storage Backends)

| Backend ID | 存储介质 | 适用平台 | 并发安全要求 |
| --- | --- | --- | --- |
| `sdam-v2` | PMIC SDAM 非易失寄存器字节 | Qualcomm ARM64 移动平台（如 SM8750） | OS 内 `MUST` 通过内核 `nvmem` 或受锁 kext sysctl 访问，`MUST NOT` 在用户态裸写 SPMI 寄存器 |
| `uefi-nvram` | UEFI Runtime Variable (`NV+BS+RT`) | 标准 ARM64/x86_64 UEFI 设备 | 使用标准 64B 控制块 + CRC32C |
| `pstore` | 持久化保留内存（ramoops/pstore） | 无 NVRAM 写入能力的嵌入式设备 | 使用标准 64B 控制块 + CRC32C，冷掉电场景仅适用于软重启切换 |
| `esp-file` | ESP 上的定长控制文件（`/EFI/OpenMultiBoot/control.bin`） | 无 PMIC/NVRAM 访问的通用设备 | 使用标准 64B 控制块 + CRC32C + 原子写盘/落盘同步 |

---

## 3. 线协议 Profile A：PMIC SDAM v2 单字节编码 (Bit-Exact Wire Profile)

本 Profile 在 SM8750 实机上经长期验证，占用 1 个字节（典型位置：SID 0 SDAM `0x7100` / `PPID 0x071`，偏移 `0x49`，紧邻 ABL 重启原因 `0x48` 与预启动健康守卫 `0x4A`）。

### 3.1 字节位域定义

| 字节值 / 模式 | 族 | 语义 |
| --- | --- | --- |
| `0x00` | Baseline | 初始干净态：`ONCE = NONE (0)`，`DEFAULT = PRIMARY/macOS (0)`。任何写入者生成 `(ONCE=0, DEFAULT=0)` 时 `MUST` 规范化存储为 `0x00`。 |
| `0xA0 \| bits` (`(v & 0xF8) == 0xA0` 且 `(v & 0x03) != 0x03`) | Frozen v1 | 遗留只读兼容族：`bit 0 = once-android`，`bit 1 = once-macos`，`bit 2 = default-android`。允许解析为输入，但 v2 写入者 `MUST NOT` 写出 v1 字节。`0xA3` 与 `0xA7`（双 ONCE 位同时置位）`MUST` 视为外来值（Foreign）。 |
| `0xE0 \| (def << 2) \| once` (`(v & 0xF0) == 0xE0`) | Active v2 | 现行标准编码：`bits[1:0]` 为 `ONCE` 字段，`bits[3:2]` 为 `DEFAULT` 字段。 |
| 其他任意字节 | Foreign | 外来值：写入者 `MUST` 拒写；选择器 `MUST` 保持原样并 Fail-Safe 启动默认系统。 |

**v2 字段取值表**：

| 字段值 | `ONCE` (`bits[1:0]`) | `DEFAULT` (`bits[3:2]`) |
| --- | --- | --- |
| `0` (`0b00`) | `NONE`（无一次性覆盖） | `PRIMARY` / `macOS` |
| `1` (`0b01`) | `ANDROID`（出厂系统） | `ANDROID`（出厂系统） |
| `2` (`0b10`) | `PRIMARY` / `macOS` | `LINUX` / `Ubuntu` |
| `3` (`0b11`) | `LINUX` / `Ubuntu` | `WINDOWS_RESERVED`（保留位，写入者 `MUST` 拒绝写入；选择器读到时 Fail-Safe 回落至 `PRIMARY`） |

> **工程说明（为何 Windows 不占用 SDAM Boot Flag）**：Windows ARM64 由 UEFI 图形选择器通过扫描或显式绑定直接链式加载 `\EFI\Microsoft\Boot\bootmgfw.efi`。预启动选择器无法直接运行 `bootmgfw.efi`，若允许写入 `once-windows` 会在无匹配固件路径时形成死锁。因此请求号 `9 (once-windows)` 与 `10 (default-windows)` 保持保留并由所有写入者显式拒绝。

### 3.2 写入请求号表 (Writer Request IDs)

| Request ID | 规范名称 | 语义 |
| --- | --- | --- |
| `1` | `once-android` | `ONCE = 1`，保留 `DEFAULT` |
| `2` | `once-macos` | `ONCE = 2`，保留 `DEFAULT` |
| `3` | `once-clear` | `ONCE = 0`，保留 `DEFAULT` |
| `4` | `default-android` | `DEFAULT = 1`，保留 `ONCE` |
| `5` | `default-macos` | `DEFAULT = 0`，保留 `ONCE` |
| `6` | `reset` | `ONCE = 0, DEFAULT = 0`（存为 `0x00`） |
| `7` | `once-ubuntu` | `ONCE = 3`，保留 `DEFAULT` |
| `8` | `default-ubuntu` | `DEFAULT = 2`，保留 `ONCE` |
| `9` | `once-windows` | **RESERVED / REFUSED** |
| `10` | `default-windows` | **RESERVED / REFUSED** |

### 3.3 预启动选择器决策顺序 (Pre-OS Selector Decision Order)

选择器 `MUST` 严格按以下顺序决策：

1. **运行环境守卫**：若未处于预期特权级/MMU 状态、或平台传递了出厂恢复模式/关机充电标志（如 `bootmonitor.bootmode=recovery` / `poweroff_cg`）、或未携带 UEFI 载荷 -> 直接跳转 `STOCK`（不写控制字节）。
2. **音量下键急停**：若防抖检测到 `Vol-Down` 按下 -> 跳转 `FASTBOOT`（不写控制字节）。
3. **控制字节可读性与所有权检查**：若读取失败或字节为 Foreign -> 不写控制字节；若 `Vol-Up` 按下则跳转 `ANDROID`，否则跳转 `PRIMARY/macOS`。
4. **目标解析与音量上键翻转**：
   - 有效目标优先取 `ONCE`，否则取 `DEFAULT`（`WINDOWS_RESERVED` 回落 `PRIMARY`）。
   - 若 `Vol-Up` 按下，执行逃生翻转：`ANDROID <-> PRIMARY/macOS`，`LINUX/Ubuntu -> PRIMARY/macOS`（保留 `DEFAULT` 不变）。
5. **原子消费 `ONCE`**：若进入时存在有效 `ONCE`，选择器 `MUST` 将 `(ONCE=0, DEFAULT=old_default)` 写回并回读验证；若写回或验证失败 -> 强制改跳 `PRIMARY/macOS`。
6. **决策记录交接（Decision Record）**：当选择器跳转至 UEFI 路径时，因 `ONCE` 已被消费清零，选择器 `SHOULD` 在约定的保留内存页写入 48 字节（6 × `uint64_t`）决策记录（包含魔数、版本号、读取前字节、目标码、按键状态、当前实时字节；**魔数最后写入**）。UEFI 选择器仅在魔数、版本匹配且记录中的“当前字节”与实时重读的 SDAM 字节一致时采信该记录（防止 RAM Fastboot 场景误读陈旧记录）。

---

## 4. 线协议 Profile B：通用 64 字节跨平台控制块 (Generic Control Block)

面向 `uefi-nvram`、`pstore` 与 `esp-file` 后端，规范定义对齐无关、小端序（Little-Endian）的 64 字节定长结构：

| 偏移 | 长度 | 字段 | 说明 |
| --- | --- | --- | --- |
| `0x00` | 8 B | `magic` | ASCII `"OMBCv1\0\0"` (`4F 4D 42 43 76 31 00 00`) |
| `0x08` | 2 B | `version` | `1` (`uint16_le`) |
| `0x0A` | 2 B | `flags` | `bit 0 = USING_ROLLBACK`，`bit 1 = LAST_FAILED`，其余保留为 `0` |
| `0x0C` | 4 B | `generation` | 单调递增代次计数（每次有效写入 `+1`） |
| `0x10` | 1 B | `guard_fail_count` | 预启动失败计数（`0..3`） |
| `0x11` | 1 B | `guard_max_fails` | 最大失败阈值（默认 `2`） |
| `0x12` | 2 B | `reserved` | 填 `0` |
| `0x14` | 16 B | `once_id` | NUL 填充的 UTF-8 条目 ID（空字符串表示 `NONE`） |
| `0x24` | 16 B | `default_id` | NUL 填充的 UTF-8 条目 ID（空字符串表示使用清单 `boot.default`） |
| `0x34` | 8 B | `last_error_code` | 最近一次引导失败/守卫错误码（`uint64_le`） |
| `0x3C` | 4 B | `crc32` | 覆盖 `0x00..0x3B`（前 60 字节）的标准 IEEE CRC-32 |

- 任何读取者在发现非全零且 `magic` 或 `crc32` 不匹配时，`MUST` 将其视为损坏/外来块，拒绝自动覆盖并回退到清单默认项。

---

## 5. 防死循环健康守卫有限状态机 (Anti-Bootloop Health Guard FSM)

健康守卫由**预启动层（Pre-OS Guard）**与**系统内层（In-OS Runtime Guard）**协同闭环构成。

### 5.1 启用作用域 (Scope)

- 预启动守卫 `MUST ONLY` 对持久化受保护条目启用（例如 `persistent = true` 且 `guard != "never"`，或 `guard = "always"`）。
- 预启动守卫 `MUST NOT` 对以下场景启用：
  - 挥发性 RAM 测试镜像（`persistent = false` / `data-persist=0`）；
  - Maintenance OS 与工具动作项；
  - Windows ARM64（避免干扰 WinRE 自动修复状态机）。

### 5.2 SDAM 预启动守卫单字节编码 (Offset `0x4A`)

| 位域 / 值 | 含义 |
| --- | --- |
| `0x00` | `CLEAN`：健康空闲态（`count = 0, flags = 0`） |
| `0x50 \| (count & 0x03) \| flags` | 本协议所有：`magic = 0x50`（高 4 位），`count` 占 `bits[1:0]`（`0..3`），`bit 2 (0x04) = USING_ROLLBACK`，`bit 3 (0x08) = LAST_FAILED` |
| 其他任意字节 | `FOREIGN`：外来值，**绝不写入**，守卫降级为只读旁路（`FOREIGN_BYPASS`） |

### 5.3 状态转移图 (Formal Finite-State Machine)

```mermaid
stateDiagram-v2
    [*] --> CLEAN_0x00 : 正常健康解除 / 出厂态
    CLEAN_0x00 --> ARMED_PRIMARY_0x51 : 预启动检查 (count=0)<br/>写入 0x51 -> 启动 Primary
    LAST_FAILED_0x58 --> ARMED_PRIMARY_0x51 : 用户手动再次开机 (count=0)<br/>写入 0x51 -> 启动 Primary

    ARMED_PRIMARY_0x51 --> CLEAN_0x00 : OS 达成里程碑 + 存活 180s<br/>解除守卫 (0x51 -> 0x00)
    ARMED_PRIMARY_0x51 --> ARMED_ROLLBACK_0x56 : 崩溃/卡死/加载失败后重启 (count=1)<br/>存在有效 Rollback -> 写 0x56 启动 Rollback
    ARMED_PRIMARY_0x51 --> HALT_DECISION : 失败重启 (count=1) 且无有效 Rollback

    ARMED_ROLLBACK_0x56 --> CLEAN_0x00 : Rollback OS 健康就绪<br/>解除守卫 (0x56 -> 0x00)
    ARMED_ROLLBACK_0x56 --> HALT_DECISION : Rollback 亦失败重启 (count>=2)

    state HALT_DECISION {
        [*] --> CHECK_PWR : 写 0x58 (count=0 | LAST_FAILED)<br/>防止锁死下次手动开机
        CHECK_PWR --> HALT_FASTBOOT : USB/按键在位 且 电量 >= 3600mV<br/>(或电压未知=0) -> 设置 bootloader 原因并冷复位
        CHECK_PWR --> HALT_SHUTDOWN : 拔线状态 或 电量 < 3600mV<br/>-> 显示警示横幅后 EfiResetShutdown 安全关机
    }

    HALT_FASTBOOT --> LAST_FAILED_0x58 : 等待修复
    HALT_SHUTDOWN --> LAST_FAILED_0x58 : 保护电池，等待手动开机
```

### 5.4 关键安全不变量 (Safety Invariants)

1. **停机不锁死下次手动开机**：触发 `HALT_FASTBOOT` 或 `HALT_SHUTDOWN` 时，固件 `MUST` 将计数复位为 `0` 并置位 `LAST_FAILED`（写入 `0x58`），确保用户在修复或手动按电源键后能够重新进入正常引导流程，而不会被永久锁死。
2. **低电量绝对优先关机**：当电池电压可读且 `0 < battery_mv < low_battery_mv`（默认 `3600 mV`）时，即使插入 USB 或按住按键，守卫 `MUST` 选择 `HALT_SHUTDOWN`，防止在低电状态滞留 Fastboot 屏幕导致过放。
3. **加载器早期错误即时升级**：若主内核载荷在 `ExitBootServices` 之前即被加载器拒绝（例如损坏的内核格式或缺失关键文件），引导器 `SHOULD` 在同一轮启动内立即重评估守卫状态，直接升级至 Rollback 或 Halt，省去一次无效复位周期。
4. **回滚载荷预验证**：在决定进入 `ROLLBACK` 状态前，固件 `MUST` 验证 `rollback_id` 对应的全部必需文件（如内核、ADT/DTB、TrustCache、Initrd）在卷上均存在且非空；任一缺失即视作“无有效回滚”，直接升级至 `HALT`。
5. **系统内看门狗与有序重启免误伤**：
   - OS 内核启动早期 `MUST` 接管硬件或 Hypervisor 看门狗（典型：32 s 咬合、10 s 喂狗）、开启每核活跃性检测，并将重启原因暂设为 `bootloader`。
   - 当且仅当进程启动里程碑（如 `launchd` / `systemd` / `loginwindow`）已触发**且**运行时间达到 `guard_timeout_sec`（默认 180 s）后，OS `MUST` 解除守卫：将 `0x4A` 清回 `0x00`（仅限自有字节）并将重启原因恢复为 `normal`。
   - 若里程碑已达成后用户主动发起有序重启（`reboot(2)` 非 Panic 路径），内核 `SHOULD` 将重启原因恢复为 `normal`，避免正常维护重启被误送入 Fastboot。
   - 若已有显式 `reset fastboot` 重启流程开始，健康回调 `MUST NOT` 覆盖已写入的 `bootloader` 重启原因。
