# 安全策略 (Security Policy)

[简体中文](#简体中文) | [English](#english)

## 简体中文

### 受支持的版本

| 版本 | 支持状态 |
| --- | --- |
| `1.0.0-rc1` | 支持（`v1.0.0` GA 候选版，活跃修复；GA 后以 `1.0.0` 继续支持） |
| `0.6.0` | 快照归档，修复回溯视情况而定 |
| `0.3.0` / `0.1.0` | 快照归档，不承诺修复回溯 |

### 报告漏洞

- 请**私密披露**，不要在公开 Issue / PR 中直接描述漏洞细节。
- 首发联系人为占位地址 `security@example.invalid`（`example.invalid` 为 RFC 保留的占位域名，显然不是真实邮箱；正式联系人将在 `v1.0.0` GA 前在 GitHub 组织设置中公布）。
- 报告请尽量包含：受影响版本与 commit、使用的后端（`sdam-v2` / `uefi-nvram` / `pstore` / `esp-file`）、复现步骤、`multibootctl --json` 输出与相关日志。
- 维护者承诺：先确认复现，再评估影响面（线协议、清单 Schema、切换器 ABI），并在修复发布后公开通告。

### 受支持的平台

- **macOS arm64**：原生 `multibootctl` CLI 与 SwiftUI 启动磁盘辅助面板（`apps/macos-startup-disk/`）。
- **Linux arm64 / x86_64**：`multibootctl` CLI + systemd 健康确认集成。
- **UEFI 固件（EDK II / Project Mu）**：独立 `OpenMultiBootPkg` picker 与瘦应用。
- **Android（出厂系统集成，`nvmem` 路径）**：随 `v1.0.0` GA 路线图交付。

### 加固要点（设计层缓解）

- **零 libc 纯独立核心**：核心库与 picker 库不使用标准库与堆分配（`make test-freestanding` 以 `nm -u` 强制），从结构上消除常见内存/分配攻击面；全程 `-Wall -Wextra -Werror` + ASan/UBSan 测试。
- **验证写（Verified Writes）**：所有控制块写入必须读回校验（SHA-256 / 字节级回读）后方可视为生效；写失败即回退默认/恢复路径。
- **外来字节拒写（Foreign-Byte Refusal）**：所有权校验失败的外来或损坏控制单元一律只读拒写、零写入，绝不覆盖非本规范持有的后端状态。
- **`ONE_SHOT` 原子消费**：一次性切换在预启动阶段原子消费并回读校验，OS 交接前不可被第三方进程重复消费或篡改。
- **防死循环与电池安全**：持久化实验系统 2 次失败自动回滚/停机；离电或低电量（`< 3600 mV`）安全关机，杜绝夜间死循环烧干电池；系统内 180 秒看门狗里程碑。
- **载荷完整性**：SHA-256 载荷校验为规范强制项，可选 Ed25519 / AVB 信任链（详见 [Spec 05](spec/v1.0/05-security-and-conformance.md)）。

## English

### Supported versions

| Version | Support status |
| --- | --- |
| `1.0.0-rc1` | Supported (`v1.0.0` GA candidate, active fixes; support continues as `1.0.0` after GA) |
| `0.6.0` | Snapshot archive, fix backporting case by case |
| `0.3.0` / `0.1.0` | Snapshot archive, no fix-backport commitment |

### Reporting a vulnerability

- Please disclose **privately**; do not describe the vulnerability directly in a public issue or pull request.
- The initial contact address is the placeholder `security@example.invalid` (`example.invalid` is an RFC-reserved placeholder domain — clearly not a real mailbox; the official contact will be published in the GitHub organization settings before `v1.0.0` GA).
- Reports should include: affected version and commit, backend in use (`sdam-v2` / `uefi-nvram` / `pstore` / `esp-file`), reproduction steps, `multibootctl --json` output, and relevant logs.
- Maintainers commit to: confirm reproduction first, then assess the blast radius (wire protocol, manifest schema, switcher ABI), and publish an advisory after the fix ships.

### Supported platforms

- **macOS arm64**: native `multibootctl` CLI and the SwiftUI Startup Disk companion (`apps/macos-startup-disk/`).
- **Linux arm64 / x86_64**: `multibootctl` CLI + systemd health-confirm integration.
- **UEFI firmware (EDK II / Project Mu)**: the standalone `OpenMultiBootPkg` picker and thin application.
- **Android (stock-system integration, `nvmem` path)**: delivered along the `v1.0.0` GA roadmap.

### Hardening notes (design-level mitigations)

- **Zero-libc freestanding core**: the core and picker libraries use no standard library and no heap allocation (enforced by `make test-freestanding` via `nm -u`), structurally eliminating common memory/allocation attack surfaces; `-Wall -Wextra -Werror` plus ASan/UBSan tests throughout.
- **Verified writes**: every control-block write must be read-back verified (SHA-256 / byte-level read-back) before it is considered effective; write failure falls back to the default/recovery path.
- **Foreign-byte refusal**: ownership-verification failures against foreign or corrupt control cells result in strict read-only, zero-write behavior — state not owned by this specification is never overwritten.
- **Atomic `ONE_SHOT` consumption**: one-shot switches are consumed atomically during the pre-OS phase with read-back verification before OS handoff, so third-party processes cannot double-consume or tamper with them.
- **Anti-bootloop & battery safety**: guarded persistent entries auto-rollback/halt after 2 failures; a clean shutdown executes when unplugged or at low battery (`< 3600 mV`), structurally eliminating overnight bootloop battery drain; the in-OS 180 s watchdog milestone disarms the guard.
- **Payload integrity**: SHA-256 payload verification is mandatory in the specification, with optional Ed25519 / AVB trust chains (see [Spec 05](spec/v1.0/05-security-and-conformance.md)).
