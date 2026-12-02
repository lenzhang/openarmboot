# OpenArmBoot Specification 01 · Architecture & Declarative Manifest

> **规范编号**: OAB-SPEC-001 · **版本**: v1.0 · **状态**: Standard Draft  
> **关键词约定**: 本文档中的 `MUST`、`MUST NOT`、`REQUIRED`、`SHOULD`、`SHOULD NOT`、`MAY` 均按 [RFC 2119](https://www.rfc-editor.org/rfc/rfc2119) 解释。  
>
> **商标声明（Trademark Notice）**：Arm® 是 Arm Limited（或其子公司或关联公司）在美国和/或其他国家/地区的注册商标。OpenArmBoot 是一个独立的开源项目，与 Arm Limited 不存在任何隶属、赞助或背书关系。*Arm® is a registered trademark of Arm Limited (or its subsidiaries or affiliates) in the US and/or elsewhere. OpenArmBoot is an independent open-source project and is not affiliated with, sponsored by, or endorsed by Arm Limited.*

---

## 1. 范围与设计原则 (Scope & Design Principles)

本规范定义 OpenArmBoot 的系统分层架构、存储与分区共存契约、EFI 系统分区（ESP）目录结构，以及声明式引导清单 `armboot.toml` 的语法、语义与校验规则。

OpenArmBoot 遵循四项核心工程原则：

1. **零侵入式出厂共存（Zero-Invasive Coexistence）**：多系统引导器 `MUST NOT` 篡改出厂操作系统的核心分区、硬件校准分区或备份槽位；在设备固件未启用 UEFI 或进入出厂恢复模式/关机充电模式时，系统 `MUST` 无条件回落到出厂启动链路。
2. **声明式单一事实源（Declarative Single Source of Truth）**：所有可启动操作系统、回滚载荷、维护系统与固件动作均由 `armboot.toml` 声明，并经 [`schema/armboot.v1.schema.json`](../../schema/armboot.v1.schema.json) 机器校验。
3. **内存测试优先于持久化（RAM Payload Precedence）**：当开发或调试阶段通过 Fastboot/RAM 方式注入自带清单的内存盘（RAM Disk）时，引导器 `SHOULD` 优先使用 RAM 卷中的配置与载荷，而不污染板载持久化 ESP 与用户数据区。
4. **向后兼容现有生态（Backward Compatibility）**：符合本规范的 UEFI 引导器 `SHOULD` 支持自动兼容发现遗留清单路径 `/EFI/UniXNU/unixnu.toml` 与 `/EFI/OpenMultiBoot/multiboot.toml`，使既有 ARM64 多系统部署可零痛迁移（详见 §3.3）。

---

## 2. 分层引导架构 (Layered Boot Architecture)

```text
+-----------------------------------------------------------------------+
| Layer 0 · SoC BootROM / OEM Bootloader (ABL / U-Boot / Platform UEFI) |
+-----------------------------------+-----------------------------------+
                                    | (EL1 / MMU-off / FDT or Native UEFI)
                                    v
+-----------------------------------------------------------------------+
| Layer 1 · Pre-OS Selector (可选，面向非原生 UEFI 移动设备)              |
|  - 检查启动环境安全守卫 (EL1/MMU-off/recovery/off-mode charging)        |
|  - 硬件按键急停 (Vol-Down -> Fastboot; Vol-Up -> OS 翻转逃生)          |
|  - 读取 Boot Control ABI，原子消费 ONE_SHOT 并写入 Decision Record     |
|  - 分发至 Stock Kernel 或 UEFI Firmware Payload                       |
+-------------------+-----------------------------------+---------------+
                    | Stock Leg                         | UEFI Leg
                    v                                   v
         +---------------------+             +--------------------------+
         | Stock OS (Android)  |             | Layer 2 · UEFI Firmware  |
         | 出厂分区零修改       |             | + OpenArmBoot Picker   |
         +---------------------+             +------------+-------------+
                                                          |
                +-------------------+---------------------+--------------------+
                v                   v                     v                    v
         +-------------+     +-------------+       +-------------+      +-------------+
         | macOS (XNU) |     | Linux/Ubuntu|       |Windows ARM64|      | Maintenance |
         | +Guard FSM  |     | EFI / GRUB  |       | bootmgfw.efi|      | Linux (RAM) |
         +-------------+     +-------------+       +-------------+      +-------------+
```

- 在**原生 UEFI 平台**（如 ARM64 笔记本、SBBR 服务器、x86_64 PC）上，Layer 1 可省略，固件直接进入 Layer 2 的 OpenArmBoot UEFI 启动器。
- 在**移动 SoC 平台**（如采用 Qualcomm ABL + Android `boot_a` 的平板/手机）上，Layer 1 驻留在 `boot_a` 的复合镜像中（通过重定向内核入口指令跳转至无重定位选择器代码，保留原厂内核主体字节不变），实现在不破坏 Android 启动链的前提下引入完整 UEFI 多系统能力。

---

## 3. 存储与分区共存契约 (Storage & Partition Coexistence Contract)

### 3.1 出厂分区不可触碰不变量 (Stock Partition Invariants)

任何安装器、引导器或跨系统工具 `MUST NOT` 对以下出厂受保护分区执行写入、裁剪或格式化操作：

- **引导与安全固件区**：`xbl`、`abl`、`tz`、`hyp`、`vbmeta`、`dtbo`、`keymaster` 等底层固件分区。
- **出厂核心系统区**：`userdata`、`super`、`metadata` 及 OEM 出厂保留分区号段（例如典型 UFS LUN 0 上的出厂分区 `#1..#33`）。
- **设备唯一不可再生区**：`persist`、调制解调器/射频校准（`modemst1`/`modemst2`/`fsg`/`efs`）等分区。
- **A/B 灾备槽位**：处于备用状态的 `_b`（或非活跃）出厂槽位（例如 `boot_b`、`vendor_boot_b`、`init_boot_b`），确保任意时刻均可切回纯出厂系统。

### 3.2 多系统分区布局规范

多系统组件 `MUST` 安置于出厂分区之外的独立非重叠 GPT 分区中：

| 分区角色 | 推荐文件系统 | 典型 GPT 命名 | 职责 |
| --- | --- | --- | --- |
| **Multi-OS ESP** | FAT32 | `esp` / `armboot_esp` | 存放 `armboot.toml`、内核载荷、设备树、回滚映像与工具 |
| **OS RootFS** | APFS / ext4 / NTFS | `os_rootfs` / `linux_rootfs` | 各操作系统的根文件系统 |
| **Persistent Data** | APFS / ext4 / Btrfs | `os_data` / `linux_data` | 用户持久化数据卷（仅在明确声明 `persistent = true` 时挂载） |

对 GPT 分区表执行扩容或新增多系统分区时，安装器 `MUST`：
1. 校验保护性 MBR 与所有出厂分区表项字节完全一致；
2. 先写入并 SHA-256 回读校验 Backup GPT，再写入并回读校验 Primary GPT；
3. 写入后重新解析分区表并验证零重叠与 CRC32 校验和。

### 3.3 ESP 标准目录结构 (ESP Directory Layout)

引导器 `MUST` 按以下优先级在已暴露的 FAT 卷上发现引导清单（RAM 注入卷优先于板载磁盘卷）：

1. `/EFI/OpenArmBoot/armboot.toml`（v1.0 标准路径）
2. `/EFI/OpenMultiBoot/multiboot.toml`（向后兼容遗留路径：早期草案 OpenMultiBoot 清单，仅读取识别，不回写）
3. `/EFI/UniXNU/unixnu.toml`（向后兼容遗留路径：更早的 UniXNU 部署，仅读取识别，不回写）

> **遗留清单兼容性说明**：符合本规范的引导器 `SHOULD` 自动识别上述遗留清单文件名与目录名，将其按 v1 语义解析；对遗留路径的写入（控制块、状态更新）`SHOULD` 仅发生在升级到 `/EFI/OpenArmBoot/armboot.toml` 之后。

标准 ESP 目录树如下：

```text
/EFI/
├── OpenArmBoot/
│   ├── armboot.toml                  # 声明式引导清单（上限 64 KiB，UTF-8）
│   ├── control.bin                     # 可选：当 backend = "esp-file" 时的 64B 控制块
│   ├── Payloads/
│   │   ├── darwin/
│   │   │   ├── kernel.macho            # 主 XNU 内核集合
│   │   │   ├── kernel.macho.adt        # Apple Device Tree
│   │   │   ├── kernel.macho.trustcache # 静态 TrustCache
│   │   │   ├── scratch-data.img        # 可选 Initrd / Scratch
│   │   │   └── rollback/               # 自动回滚载荷目录（完整独立的 kernel/.adt/.trustcache）
│   │   ├── linux/
│   │   │   ├── vmlinuz                 # Linux 内核 / EFI Stub
│   │   │   ├── initrd.img
│   │   │   └── board.dtb
│   │   └── maint/                      # 自包含 Maintenance Linux（纯内存盘）
│   │       ├── Image
│   │       ├── initrd.gz
│   │       └── board.dtb
│   └── Tools/
│       └── Shell.efi                   # 可选：AArch64/x86_64 UEFI Shell
├── ubuntu/                             # 标准发行版 UEFI 引导目录（自动兼容发现）
│   └── grubaa64.efi
└── Microsoft/                          # 标准 Windows ARM64 引导目录（可共享或独立 ESP）
    └── Boot/
        └── bootmgfw.efi
```

---

## 4. 声明式引导清单规范 (`armboot.toml`)

清单文件 `MUST` 为合法的 UTF-8 编码 TOML v1.0 文档，大小 `MUST NOT` 超过 **65,536 字节（64 KiB）**。引导器 `MUST` 完整解析并通过语法校验后方可使用任何条目；遇到语法错误或超限时 `MUST` 拒绝执行自动启动并进入错误恢复菜单。

完整机器校验规则见 [`schema/armboot.v1.schema.json`](../../schema/armboot.v1.schema.json)。

### 4.1 顶层与 `[boot]` 配置段

| 字段 | 类型 | 必填 | 约束与语义 |
| --- | --- | --- | --- |
| `version` | integer | 是 | `MUST` 为 `1`。 |
| `boot.default` | string | 是 | 默认启动条目 ID，`MUST` 对应一个 `enabled = true` 的 `[[entry]]`。 |
| `boot.timeout` | integer | 是 | `-1`：无限等待用户输入；`0`：静默立即启动默认项；`1..300`：倒计时秒数（图形选择器 `MAY` 将可见倒计时上限截断为 9 秒）。 |
| `boot.picker_mode` | string | 否 | `"graphical"`（默认）、`"text"` 或 `"silent"`。 |
| `boot.auto_detect_windows` | boolean | 否 | 默认 `true`。为 `true` 时固件自动扫描所有暴露的 FAT 卷以探测 `\EFI\Microsoft\Boot\bootmgfw.efi`。 |
| `boot.guard_timeout_sec` | integer | 否 | 默认 `180`。系统内健康确认窗口（秒）；为 `0` 表示关闭运行时窗口，若 `> 0` 则 `MUST >= 60`。 |
| `boot.guard_max_fails` | integer | 否 | 默认 `2`（范围 `1..3`）。预启动健康守卫触发停机/恢复前的连续失败次数上限。 |
| `boot.low_battery_mv` | integer | 否 | 默认 `3600`（范围 `3000..4200`）。低于该电压时，守卫停机 `MUST` 强制安全关机而非进入 Fastboot。 |

### 4.2 `[control]` 后端配置段

| 字段 | 类型 | 说明 |
| --- | --- | --- |
| `control.backend` | string | `"sdam-v2"`、`"uefi-nvram"`（默认）、`"pstore"` 或 `"esp-file"`。 |
| `control.sdam_ppid` | integer | 当 `backend = "sdam-v2"` 时必填，例如 `0x071`（十进制 `113`）。 |
| `control.flag_offset` | integer | Boot Flag 偏移字节（如 `0x49` = `73`），`MUST NOT` 与 `guard_offset` 相同。 |
| `control.guard_offset` | integer | Health Guard 偏移字节（如 `0x4A` = `74`）。 |
| `control.nvram_guid` | string | 当 `backend = "uefi-nvram"` 时指定标准 UUID。 |
| `control.esp_control_path` | string | 当 `backend = "esp-file"` 时指定相对 ESP 路径（不得包含 `..`）。 |

### 4.3 `[[entry]]` 条目规范

每个 `[[entry]]` 对象描述一个操作系统载荷或固件动作：

- `id`（必填，唯一）：匹配 `^[a-z0-9][a-z0-9._-]{0,63}$`，清单内 `MUST NOT` 重复。
- `title`（必填）：用于图形选择器与 CLI 展示的名称。
- `type`（必填）：取值为 `"xnu"` | `"linux"` | `"efi"` | `"windows"` | `"android"` | `"action"`。
- `role`（可选，默认 `"primary"`）：`"primary"` | `"rollback"` | `"diagnostic"` | `"maintenance"` | `"tool"`。
- `path`：对 `type` 为 `"xnu"`、`"linux"`、`"efi"` 而言 `MUST` 非空；对 `type = "windows"` 为可选（默认 `\EFI\Microsoft\Boot\bootmgfw.efi`）；对 `type = "action"` 禁止提供。所有路径 `MUST NOT` 包含路径穿越段（`..`）。
- `action`：当且仅当 `type = "action"` 时 `MUST` 提供，取值为 `"android"` | `"tools"` | `"shutdown"` | `"reset"` | `"fastboot"`。
- `partguid` / `label`：可选卷定位条件（GPT 唯一分区 GUID 与大小写不敏感的 FAT 卷标）。若两者同时指定，固件 `MUST` 要求同时匹配（逻辑与）。显式条目验证通过时优先于自动扫描。
- `persistent`（布尔，默认 `false`）与 `guard`（`"auto"` | `"always"` | `"never"`，默认 `"auto"`）：
  - 当 `guard = "auto"` 时，持久化 XNU/受保护条目自动纳入防死循环守卫；纯内存盘（`persistent = false`）、`role = "maintenance"` 与 `type = "windows"` `MUST NOT` 启用防死循环守卫。
  - 若条目指定了 `rollback_id`，目标条目 `MUST` 存在、`enabled = true`、`role = "rollback"`、与主条目 `type` 一致，且 `MUST NOT` 指向自身。
- `sha256` / `signature`：可选完整性摘要（64 位小写十六进制 SHA-256）与分离签名（见 [Spec 05](05-security-and-conformance.md)）。

### 4.4 语义不变量汇总 (Semantic Invariants)

校验器（[`tools/armboot_validate.py`](../../tools/armboot_validate.py)）除验证 JSON Schema 外，`MUST` 强制检查以下不变量：

1. 所有 `entry[].id` 全局唯一；
2. `boot.default` 必须指向一个已定义且 `enabled != false` 的条目，且该条目 `role` 不应为 `"rollback"`；
3. `boot.guard_timeout_sec` 若非 0，则 `MUST >= 60`；
4. 若 `control.backend == "sdam-v2"`，则 `sdam_ppid`、`flag_offset`、`guard_offset` 均必填且 `flag_offset != guard_offset`；
5. 所有文件路径（`path`/`initrd`/`dtb`/`adt`/`trustcache`/`esp_control_path`）不得包含 `..` 路径穿越或空字节；
6. `type == "windows"` 且 `guard == "always"` 被拒绝（保护原生 WinRE 语义）；
7. `rollback_id` 必须指向有效的、已启用的、同类型且 `role == "rollback"` 的不同条目。

---

## 5. 参考清单示例

- 完整 5 系统平板参考清单：[`examples/armboot-arm64-tablet.toml`](../../examples/armboot-arm64-tablet.toml)
- Level 1 最小合规清单：[`examples/armboot-minimal.toml`](../../examples/armboot-minimal.toml)
