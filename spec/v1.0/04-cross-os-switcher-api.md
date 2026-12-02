# OpenMultiBoot Specification 04 · Cross-OS Switcher API (`multibootctl`)

> **规范编号**: OMB-SPEC-004 · **版本**: v1.0 · **状态**: Standard Draft  
> **关键词约定**: 本文档中的 `MUST`、`MUST NOT`、`REQUIRED`、`SHOULD`、`SHOULD NOT`、`MAY` 均按 [RFC 2119](https://www.rfc-editor.org/rfc/rfc2119) 解释。

---

## 1. 概述 (Overview)

在多系统设备上，用户应能够在**当前运行的任意操作系统内**查看已安装的系统列表、设置下一次重启切换的目标、更改持久默认启动系统、查询或解除健康守卫状态。本规范定义统一的命令行工具接口 `multibootctl`、结构化 JSON 输出契约、标准退出码以及各操作系统的集成要求。

---

## 2. `multibootctl` 标准命令行接口 (CLI Contract)

所有平台的 CLI 实现 `MUST` 支持以下子命令与全局选项：

### 2.1 全局选项

| 选项 | 说明 |
| --- | --- |
| `--json` | 输出机器可读的 UTF-8 JSON 对象至 `stdout`（错误信息仍走 `stderr` 或 JSON `error` 字段）。 |
| `--dry-run` | 仅计算并打印预期状态变更，**绝不打开硬件写后端**，亦不执行重启。 |
| `--backend <name>` | 显式选择控制后端：`auto`（默认）、`sdam-v2`、`uefi-nvram`、`pstore`、`esp-file`、`mock`。 |
| `--manifest <path>` | 指定 `multiboot.toml` 路径（用于离线校验或清单探测）。 |

### 2.2 标准子命令

| 子命令 | 语义 | 权限要求 |
| --- | --- | --- |
| `multibootctl status` | 读取并展示当前 Boot Control（`default`、`once`、所有权状态）与 Health Guard（计数、标志位、状态）。 | 只读（平台允许时普通用户可读） |
| `multibootctl list` | 枚举已发现的 `multiboot.toml` 条目并实时校验其对应卷与载荷文件是否存在。 | 只读 |
| `multibootctl next <id> [--reboot]` | 设置 `ONCE = <id>`（保留 `DEFAULT`）；验证读回一致后，若指定 `--reboot` 再触发系统重启。 | 管理员 / Root / 写门禁开启 |
| `multibootctl default <id>` | 设置 `DEFAULT = <id>`（保留已有 `ONCE`，并在提示中明确告知若存在 `ONCE` 将优先于新默认生效）。 | 管理员 / Root / 写门禁开启 |
| `multibootctl clear-next` | 清除挂起的 `ONCE` 覆盖项（保留 `DEFAULT`）。 | 管理员 / Root / 写门禁开启 |
| `multibootctl reset` | 恢复出厂基线态（`ONCE = none`，`DEFAULT = primary/manifest-default`）。 | 管理员 / Root / 写门禁开启 |
| `multibootctl health-confirm` | OS 确认本次启动已健康就绪：清除预启动守卫计数回 `0x00`（仅限自有字节）并恢复正常重启原因。 | 管理员 / Root / 系统服务 |
| `multibootctl guard-status` | 仅查询预启动与系统内健康守卫详细状态。 | 只读 |
| `multibootctl validate <file>` | 对指定 `multiboot.toml` 执行 Schema 与语义不变量校验。 | 无需特权 |

### 2.3 标准退出码 (Exit Codes)

所有实现 `MUST` 遵守以下退出码契约（与底层 Shell 桥接完全一致）：

| 退出码 | 语义 |
| --- | --- |
| `0` | 操作成功（含读回校验通过）。 |
| `1` | 参数错误或清单校验失败。 |
| `2` | 后端不可访问或 I/O 读取失败（如找不到 `nvmem` 节点、NVRAM 不可读）。 |
| `3` | **策略拒写**：控制单元包含外来（Foreign）字节、请求项为保留值（如 `once-windows` / `default-windows`）、或目标条目在卷上未通过存在性复核。 |
| `4` | 权限不足或内核写门禁未开启（例如非 Root，或内核写开关未启用）。 |
| `5` | **读回校验不匹配（Read-Back Mismatch）**：写入后重读值与期望值不一致。调用方 `MUST NOT` 继续触发自动重启。 |

---

## 3. 结构化 JSON 输出规范 (JSON Schema)

使用 `--json` 时，`stdout` `MUST` 输出单个合法的 JSON 对象，并包含 `schema_version`（当前为 `1`）：

### 3.1 `multibootctl status --json`

```json
{
  "schema_version": 1,
  "backend": "sdam-v2",
  "control": {
    "owned": true,
    "raw_hex": "0xe3",
    "default": "macos",
    "once": "ubuntu",
    "effective_next": "ubuntu"
  },
  "guard": {
    "owned": true,
    "raw_hex": "0x00",
    "state": "clean",
    "fail_count": 0,
    "using_rollback": false,
    "last_failed": false,
    "runtime_healthy": true
  }
}
```

### 3.2 `multibootctl list --json`

```json
{
  "schema_version": 1,
  "manifest_path": "/EFI/OpenMultiBoot/multiboot.toml",
  "default": "macos",
  "entries": [
    {
      "id": "macos",
      "title": "macOS (Native)",
      "type": "xnu",
      "role": "primary",
      "available": true,
      "running": true,
      "guarded": true
    },
    {
      "id": "android",
      "title": "Android / HyperOS",
      "type": "action",
      "role": "primary",
      "available": true,
      "running": false,
      "guarded": false
    },
    {
      "id": "ubuntu",
      "title": "Ubuntu ARM64",
      "type": "efi",
      "role": "primary",
      "available": true,
      "running": false,
      "guarded": false
    }
  ]
}
```

---

## 4. 各操作系统集成契约 (OS-Specific Integration Contracts)

### 4.1 macOS / Darwin — 启动磁盘面板 (Startup Disk Pane)

- **GUI 与交互**：提供原生 SwiftUI/AppKit 启动磁盘界面（可集成或独立运行），展示当前已探测到的真实可用 OS 磁贴、明确标注当前运行系统、提供“仅下次重启切换”与“设为默认启动系统”模式切换器，并显示观察到的当前默认项与挂起的一次性请求。
- **二次确认与优先级提示**：仅在用户点击确认弹窗的提交按钮后方可写入控制存储；当设置持久默认且已存在挂起的 `ONCE` 项时，弹窗 `MUST` 明确告知用户“一次性切换将在下次重启优先执行”。
- **只读 ESP 探测**：在平台驱动提供只读 ESP 桥接（如 `NativeUfs` 只读接口）时直接读取清单与载荷存在性；在通用主机上通过 Disk Arbitration 以只读方式挂载 ESP 扫描。提交重启前 `MUST` 对目标系统执行一次实时存在性复核。
- **安全与权限边界**：
  - GUI 应用 `MUST NOT` 内置私自提权后门；
  - 内核级 SDAM 写入接口（如 `sysctl`）`MUST` 默认关闭写门禁（需显式引导参数开启）且要求 Root 权限，并在内核锁保护下执行读-改-写-读回原子流程；
  - 仅在底层工具返回退出码 `0`（读回校验通过）后，GUI 方可调用 `/sbin/shutdown -r now`；若写入成功但重启调用失败，界面 `MUST` 明确告知“启动项已保存，请手动重启”。

### 4.2 Linux / Ubuntu — CLI 与 systemd 健康确认单元

- **内核仲裁安全**：在 Qualcomm 等使用 SPMI 仲裁器的平台上，Linux 侧 `MUST` 通过内核 `CONFIG_NVMEM_QCOM_SDAM` 暴露的 `/sys/bus/nvmem/devices/*/nvmem`（匹配 `of_node` 指向目标 SDAM）进行访问，**严禁**用户态通过 `/dev/mem` 或裸 SPMI 接口绕过内核仲裁器直接写入。
- **权限提升**：日常桌面调用通过 `sudo` 或 `polkit` (`pkexec`) 授权，非特权调用提供清晰提示后正常退出。
- **systemd 健康确认服务**：对于启用了防死循环守卫的持久化 Linux 系统，发行版 `SHOULD` 部署标准 `multiboot-health-confirm.service`：

```ini
[Unit]
Description=OpenMultiBoot Health Confirmation
After=multi-user.target graphical.target

[Service]
Type=oneshot
ExecStart=/usr/sbin/multibootctl health-confirm
RemainAfterExit=yes

[Install]
WantedBy=multi-user.target
```

### 4.3 Android / OEM Stock OS — 切换器与防竞态约束

- Android 侧通过受控 Root / Magisk 模块或系统特权守护进程访问内核 `nvmem` 节点，暴露友好别名（`macos`、`android`、`ubuntu`、`default-*`、`clear`、`reset`、`status`），并在需要时通过标准 `reboot` 触发切换。
- 同样严禁绕过内核 SPMI 驱动进行裸寄存器写入；检测到外来字节时返回退出码 `3` 且不执行重启。

### 4.4 Windows ARM64 — 共存与集成

- 当使用 `uefi-nvram` 后端时，Windows 侧通过标准 Win32 `GetFirmwareEnvironmentVariableExW` / `SetFirmwareEnvironmentVariableExW`（`SeSystemEnvironmentPrivilege`）与 PowerShell 模块 `OpenMultiBoot` 读写 64B 控制块。
- 当平台使用 `sdam-v2` 单字节后端时，Windows 启动由图形选择器磁贴直接链式加载 `\EFI\Microsoft\Boot\bootmgfw.efi`，不占用有限的 SDAM v2 编码位（避免与无 Windows 消费者的预启动路径冲突）；从 Windows 切回其他系统时通过标准重启进入图形选择器或调用 `uefi-nvram` 后端（如固件同时支持）。

### 4.5 Maintenance OS — 离线维护与恢复系统

- Maintenance OS 为独立自包含的纯内存 Linux 镜像，驻留于 ESP `/EFI/OpenMultiBoot/Payloads/maint/`，通过图形选择器的 `Options -> Tools` 进入，**不占用主界面 OS 磁贴**。
- 它提供受控的离线修复能力：分区表只读审计（`map`）、带 SHA-256 校验的 ESP/数据卷备份与回滚、以及在主 OS 无法启动时修复 `multiboot.toml` 或重置控制存储。
