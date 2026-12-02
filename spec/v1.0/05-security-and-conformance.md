# OpenMultiBoot Specification 05 · Security Model & Conformance Certification

> **规范编号**: OMB-SPEC-005 · **版本**: v1.0 · **状态**: Standard Draft  
> **关键词约定**: 本文档中的 `MUST`、`MUST NOT`、`REQUIRED`、`SHOULD`、`SHOULD NOT`、`MAY` 均按 [RFC 2119](https://www.rfc-editor.org/rfc/rfc2119) 解释。

---

## 1. 威胁模型与安全边界 (Threat Model & Security Boundaries)

OpenMultiBoot 运行于设备解锁 Bootloader 或支持自定义 UEFI 引导的多系统环境中。本规范的安全模型不试图替代芯片厂商的硬件信任根，而是聚焦于以下四项工程安全目标：

1. **防止损坏或篡改载荷导致设备变砖**（载荷完整性校验 + 双层健康守卫）；
2. **保护出厂系统与不可再生硬件校准数据**（分区白名单隔离 + 零侵入不变量）；
3. **防止跨系统控制通道越权或破坏未知固件状态**（外来值只读拒写 + 内核写门禁）；
4. **确保开源发行与社区复现零隐私泄露**（构建产物与配置清单严格剥离设备序列号、私钥与专有固件）。

---

## 2. 载荷完整性与可选签名验证 (Payload Integrity & Verification)

### 2.1 SHA-256 清单摘要校验

- 每个核心启动条目 `SHOULD` 在 `multiboot.toml` 中声明小写 64 字符十六进制 `sha256` 字段。
- 当条目包含 `sha256` 字段时，符合 Level 3 的引导器在执行内核加载前 `MUST` 对目标载荷计算 SHA-256 并严格比对：
  - 若摘要不匹配：引导器 `MUST` 拒绝执行该载荷，在屏幕与日志输出明确错误；若该条目受健康守卫保护，则按预启动加载失败立即触发回滚或停机流程（见 [Spec 02 §5.4](02-boot-control-and-health-guard.md#54-关键安全不变量-safety-invariants)）。
- 对于需要多文件协同的载荷（如 XNU 的 `kernel.macho` + `.adt` + `.trustcache`），安装与打包工具 `MUST` 验证文件格式合法性（例如拒绝未解包的 `bplist00` 格式内核缓存），并记录整个 ESP 映像及各文件的构建清单（Build Record）。

### 2.2 可选密码学签名（Ed25519 / AVB / UEFI Secure Boot）

- **Ed25519 分离签名（可选）**：当固件内置所有者公钥并启用强制签名模式时，引导器 `MUST` 使用 Ed25519 验证 `multiboot.toml` 及其引用的载荷签名（`signature` 字段）后再解析执行。
- **Android Verified Boot (AVB 2.0) 协同**：在采用 Qualcomm ABL + AVB 的移动设备上，组合 `boot_a` 镜像 `SHOULD` 使用设备所有者的本地自定义密钥进行 AVB 签名（与 `avb_custom_key` 配合），以在启用自定义启动的同时保持锁定状态下的启动链校验。
- **UEFI Secure Boot 协同**：对于 `type = "efi"` 与 `type = "windows"` 链式加载，OpenMultiBoot `MUST` 通过标准 UEFI `LoadImage` / `StartImage` 启动，完整保留平台的安全启动策略、TPM/fTPM 度量与 Windows BitLocker 密封状态。

### 2.3 刷写与写入安全规程 (Safe Flash & Read-Back Protocol)

任何写入板载磁盘、ESP 或控制存储的工具 `MUST` 遵循“验证前不覆盖，写入后必回读”原则：

1. **前置核验**：确认待写入目标镜像与回滚镜像均存在于磁盘、可刷写且 SHA-256 与构建记录一致；
2. **全区回读校验**：写入分区或控制存储后，重新从底层块设备/介质读回并比对完整 SHA-256（或控制字节）；
3. **遇错即停**：任意校验不匹配立即中止会话并保留可回滚基线；
4. **隔离敏感数据**：设备唯一标定/传感/私钥文件在构建记录中标记为私有（`private`），其内容与真实路径 `MUST NOT` 写入公开日志或源码仓库。

---

## 3. 出厂分区保护不变量 (Stock Partition Protection Invariants)

符合本规范的安装器与维护系统 `MUST` 在自动化测试与实机执行中强制验证以下不变量：

1. **保护性 MBR 零变化**：写入 GPT 前后，LBA 0 的保护性 MBR 字节逐位一致；
2. **出厂分区表项零变化**：所有出厂 GPT 分区（包含 OEM 固件、Android `super`/`userdata`/`metadata`、校准分区 `persist`/EFS、以及全部 `_b` 槽位）的起止 LBA、Type GUID、Unique GUID、属性位与名称字节逐位一致；
3. **RAM 测试隔离**：非持久化开发测试镜像（`persistent = false`）`MUST NOT` 挂载或写入用户的持久化数据分区；
4. **控制存储只读默认**：跨系统写控制接口在系统内 `SHOULD` 默认处于受保护状态（需显式授权或写门禁开启），且在发现外来（Foreign）控制字节时 `MUST` 拒绝一切写入。

---

## 4. 一致性认证分级体系 (Conformance Certification Levels)

为便于不同复杂度的设备与固件项目渐进采纳，OpenMultiBoot v1.0 定义三级一致性认证标准：

| 认证级别 | 名称 | 核心要求 | 适用对象 |
| --- | --- | --- | --- |
| **Level 1** | **Core (基础合规)** | 1. 完整解析并遵循 `multiboot.toml` v1 Schema（[Spec 01](01-architecture-and-manifest.md)）；<br>2. 满足出厂分区零侵入与路径穿越防护；<br>3. 支持确定性默认条目启动、超时/静默快启与文本回退菜单。 | 早期板级移植、无屏嵌入式设备、最小 UEFI 引导器 |
| **Level 2** | **Guarded (可靠防变砖)** | 满足 Level 1 全部要求，外加：<br>1. 实现 [Spec 02](02-boot-control-and-health-guard.md) 启动控制 ABI（`ONE_SHOT` 原子消费 + `DEFAULT` 持久 + 外来值拒写 + 读回校验）；<br>2. 实现预启动防死循环守卫（失败 1 次自动回滚，失败 2 次按插线/电量分流 Fastboot 或安全关机，复位计数防锁死）；<br>3. 实现系统内健康里程碑与看门狗解除机制。 | 面向日常使用的双系统/多系统设备 |
| **Level 3** | **Full Multi-OS (全功能多系统)** | 满足 Level 2 全部要求，外加：<br>1. 实现 [Spec 03](03-picker-ui-and-input.md) 零堆分配定点 HiDPI GOP 图形选择器与多模态输入 + 强制外设卸载交接；<br>2. 跨 ≥3 个操作系统实现 [Spec 04](04-cross-os-switcher-api.md) `multibootctl` CLI 与 `--json` 契约；<br>3. 集成独立 Maintenance OS 恢复路径与 SHA-256 载荷完整性校验。 | 量产级平板、掌机、ARM64 多系统 PC |

---

## 5. 自动化一致性测试套件 (Automated Conformance Test Suite)

本仓库的 [`tests/test_conformance_v1.py`](../../tests/test_conformance_v1.py) 提供主机端可零硬件依赖执行的标准一致性测试集，覆盖：

- **Suite A（Spec 01 清单与 Schema 一致性）**：合法清单校验、向后兼容键检查、重复 ID 拒绝、悬空 `boot.default` 拒绝、非法路径穿越拒绝、不合法 `guard_timeout_sec`（`1..59`）拒绝、Windows 强制守卫拒绝、无效 `rollback_id` 拒绝、`sdam-v2` 冲突偏移拒绝。
- **Suite B（Spec 02 SDAM v2 字节级编码一致性）**：遍历全部 256 个字节值（`0x00..0xFF`）验证所有权分类（Baseline `0x00`、Frozen v1 `0xA0..0xA6` 排除 `0xA3/0xA7`、Active v2 `0xE0..0xEF`、其余全部为 Foreign）；验证全部 10 个请求号（`1..8` 精确输出、`9..10` Windows 保留请求强制拒写）；验证一次性消费原子性与回写失败回退；验证音量上键翻转与音量下键急停决策矩阵；验证 48 字节 Decision Record 编解码与新鲜度（Freshness）防陈旧检查。
- **Suite C（Spec 02 通用 64 字节控制块一致性）**：编解码往返、代次单调递增、CRC-32 位翻转检测与损坏块拒绝。
- **Suite D（Spec 02 防死循环健康守卫 FSM 一致性）**：完整验证 `0x00 -> 0x51 -> 0x56 -> 0x58` 状态转移、有/无 Rollback 分支、插线 vs 拔线分流、低电量（`< 3600 mV`）覆盖 USB 强制关机、停机后 `0x58` 不锁死下次手动开机、健康解除 `0x51/0x56 -> 0x00`、以及外来字节（`0x01..0x4F`, `0x60..0xFF`）零写入只读旁路。

运行方式：

```bash
python3 -m unittest discover -s tests -v
```
