# OpenArmBoot

[简体中文](README.md) | [English](README.en.md)

**面向 ARM64 / UEFI / 移动计算与平板设备的行业标准多系统引导规范与参考实现。**

**当前发布版本：`v1.0.0-rc1`**（Phase 4 · `v1.0.0` GA 候选版；版本历史见 [`CHANGELOG.md`](CHANGELOG.md)）。

> **商标声明（Trademark Notice）**：Arm® 是 Arm Limited（或其子公司或关联公司）在美国和/或其他国家/地区的注册商标。OpenArmBoot 是一个独立的开源项目，与 Arm Limited 不存在任何隶属、赞助或背书关系。*Arm® is a registered trademark of Arm Limited (or its subsidiaries or affiliates) in the US and/or elsewhere. OpenArmBoot is an independent open-source project and is not affiliated with, sponsored by, or endorsed by Arm Limited.* 详见 [`NOTICE.md`](NOTICE.md)。

OpenArmBoot 定义了一套硬件无关、非侵入式、具备防无限重启（Anti-Bootloop）保护机制的多操作系统引导架构与跨系统切换协议。本规范源自真机量产级 Qualcomm-class ARM64 平板多系统（Android + macOS + Linux/Ubuntu + Windows ARM64 + Maintenance OS）长期实测工程经验，旨在为手机、平板、掌机、ARM64 PC 与嵌入式 UEFI 设备提供统一、安全、可认证的多系统启动标准。

---

## 已适配设备

| 设备 | 实机验证范围 | 适配文档 |
| --- | --- | --- |
| TypixDeck（Raspberry Pi CM5） | 挂载系统根文件系统前，可通过内屏和内置键盘选择系统。已验证从同一块 NVMe SSD 启动 Raspberry Pi OS、Ubuntu 和 Omarchy Pi。默认等待 30 秒后启动 Raspberry Pi OS。 | [TypixDeck 接入指南](boards/raspberrypi-cm5/README.md#built-in-typixdeck-screen)、[Omarchy 小屏配置](boards/raspberrypi-cm5/omarchy/README.md) |
| 小米平板 8 Pro（`piano`，Snapdragon 8 Elite） | UniXNU 平板参考实现已验证固件启动选择器，以及从内置存储冷启动 macOS。 | [UniXNU 设备适配](https://github.com/lenzhang/UniXNU-xiaomipad8pro) |

## 界面预览

**图形启动选择器**（`OpenArmBootPkg` 参考应用通过 GOP 绘制系统卡片、焦点高亮和倒计时。方向键切换，Enter 确认，Esc 打开选项）

![OpenArmBoot UEFI Boot Picker](docs/images/uefi-picker.png)

[图形选项页](docs/images/graphical-options.png)提供返回、启动条目、文字模式、重启和关机等平台支持的操作。使用 `make graphical-preview` 可以在主机上生成两张预览图。 [图形示例与接口](edk2/OpenArmBootPkg/README.md#graphical-picker-example)

**macOS 启动磁盘辅助面板**（`apps/macos-startup-disk/` SwiftUI 原生应用：经 `armbootctl --json` 契约执行 Dry-Run 预检 + 读回验证双写，对无守卫系统强制一次性切换）

![macOS Startup Disk companion panel](docs/images/startup-disk-macos.png)

**`armbootctl` CLI 与 Spec 06 启动磁盘参考 TUI**（`tools/startup_disk_tui.py --non-interactive` 真实运行输出：`esp-file` 后端 OABCv1 控制块，一次性切换写入后读回校验通过）

![armbootctl CLI + Spec 06 TUI](docs/images/armbootctl-tui.png)

---

## 核心特性

- **零侵入式出厂系统共存**：严格保护设备出厂固件分区、Android 动态分区、校准分区（`persist`/EFS）与 A/B 备份槽位（`_b`），所有多系统载荷收敛在独立的 ESP（EFI System Partition）与非出厂数据分区中。
- **声明式引导清单（`armboot.toml`）**：机器可校验（JSON Schema Draft 2020-12），原生支持 XNU/Darwin、Linux/EFI Stub、UEFI 链式加载、Windows ARM64 自动探测与显式绑定、Android 切换动作及维护恢复系统。
- **跨系统原子启动控制 ABI**：区分**一次性切换（`ONE_SHOT`，预启动阶段原子消费并回读校验）**与**持久默认系统（`DEFAULT`）**；支持可插拔后端（PMIC SDAM v2 单字节线协议、UEFI NVRAM、pstore、ESP 控制块），内置所有权校验与外来值只读拒写保护。
- **双层防变砖 / 防电池耗尽健康守卫（Anti-Bootloop Health Guard）**：
  - **预启动层**：对持久化实验系统计数，1 次失败自动切入已验证的回滚载荷（Rollback）；2 次失败（或无有效回滚）自动终止循环——插入 USB/按键时进入 Fastboot/恢复环境，拔线或低电量（`< 3600 mV`）时直接安全关机，从结构上杜绝夜间死循环烧干电池。
  - **系统内层**：结合硬件/Hypervisor 看门狗、多核活跃性探测与可配置启动里程碑（默认 180 秒窗口），仅在系统健康就绪后解除守卫并恢复正常重启原因。
- **无堆分配 HiDPI 图形启动器与多模态输入**：支持纯黑线性帧缓冲（GOP）定点渲染、硬件音量/电源键、USB HID 键盘、Pogo/I2C 磁吸键盘（含强制总线卸载与中断屏蔽交接）以及触控屏操作。
- **统一跨系统切换接口（`armbootctl`）**：覆盖 macOS 启动磁盘面板、Linux CLI / systemd 健康确认单元、Android 切换器、Windows ARM64 与独立维护系统（Maintenance OS），提供一致的 `--json` 与 `--dry-run` 契约。
- **独立 EDK II Package 与跨 OS 启动磁盘辅助面板**：去品牌化 `OpenArmBootPkg`（硬件无关启动选择器状态机 + 瘦 UEFI 应用，零 libc）与 Spec 06 启动磁盘辅助面板契约及零依赖参考 TUI。
- **板级 BSP 集成套件（`boards/`）**：`template` 最小可复制模板 + `generic-uefi-esp` 通用 UEFI ESP 后端 + `qualcomm-sdam-v2` Qualcomm PMIC SDAM v2 后端参考，附集成指南与一致性徽章认证路径。
- **macOS SwiftUI 启动磁盘辅助面板（`apps/macos-startup-disk/`）**：SwiftPM 原生工程，经 `armbootctl --json` 契约实现只读探测、强制 Dry-Run 与读回验证双重写入。
- **端到端生命周期一致性套件（`make e2e`）**：`tests/e2e/` 模拟 `ONE_SHOT` 原子消费、`DEFAULT` 持久切换与防死循环守卫升级的完整跨系统生命周期。

---

## 系统架构

```mermaid
flowchart TD
    PWR["上电 / 复位 (SoC BootROM -> ABL / 平台固件)"] --> SEL["Pre-OS Selector<br/>(检测恢复模式 / 音量键 / 读取 Boot Control ABI)"]
    SEL -->|"Recovery / 关机充电 / 缺省安全回退"| STOCK["出厂系统 (Stock Android / OEM OS)<br/>分区 #1..#N 与 _b 槽位零侵入"]
    SEL -->|"Vol-Down 或 守卫触发(插线)"| FB["Fastboot / 平台恢复模式"]
    SEL -->|"UEFI 路径 (原子消费 ONE_SHOT<br/>写入 Decision Record)"| UEFI["UEFI 固件 + OpenArmBoot Picker<br/>(读取 armboot.toml + GOP 图形选择)"]

    UEFI -->|"选择持久化受保护系统"| GUARD["Anti-Bootloop Health Guard<br/>(count=0: 主系统 | count=1: 自动回滚<br/>count>=2: 插线进 Fastboot / 离电关机)"]
    GUARD -->|"正常 / 回滚启动"| DARWIN["macOS / Darwin (XNU)"]
    UEFI -->|"Linux / GRUB / EFI Stub"| LINUX["Linux / Ubuntu"]
    UEFI -->|"自动发现或显式链式加载 bootmgfw.efi"| WIN["Windows ARM64"]
    UEFI -->|"Tools 子菜单"| MAINT["Maintenance OS / UEFI Shell"]
    UEFI -->|"Android 动作项 (写入 ONE_SHOT + 复位)"| SEL

    DARWIN -->|"健康里程碑达成 (180s) -> 解除守卫<br/>armbootctl / Startup Disk"| CTRL[("Boot Control & Guard 存储<br/>PMIC SDAM / UEFI NVRAM / pstore / ESP")]
    LINUX -->|"systemd health-confirm<br/>armbootctl"| CTRL
    STOCK -->|"nvmem / armbootctl"| CTRL
    CTRL -.->|"下次启动读取"| SEL
    CTRL -.->|"预启动读取与更新"| GUARD
```

---

## 支持的操作系统矩阵

| 操作系统 | 载荷类型 (`type`) | 启动路径 | 跨系统切换器 | 健康守卫策略 |
| --- | --- | --- | --- | --- |
| **Android / HyperOS (Stock)** | `android` / `action` | 预启动选择器直通出厂内核；保留出厂分区与 `_b` 槽位 | `armbootctl` / `nvmem`（禁止裸写 SPMI） | 不启用（由出厂 AVB/BootControl 管理） |
| **macOS / Darwin (XNU)** | `xnu` | UEFI 加载内核集合 + 设备树（ADT/FDT）+ TrustCache + Initrd | SwiftUI 启动磁盘面板 + 受控 sysctl 写门禁 | **强制支持**：预启动 2 次失败回滚/停机 + 180s 看门狗里程碑 |
| **Linux / Ubuntu** | `linux` / `efi` | EFI Stub 或 `EFI/ubuntu/grubaa64.efi` / `shimaa64.efi` | `armbootctl` CLI + `systemd` 健康确认服务 | 可选（持久化系统推荐启用；失败可按音量上键一键翻转逃生） |
| **Windows ARM64** | `windows` | 扫描或显式绑定 `\EFI\Microsoft\Boot\bootmgfw.efi` | 图形选择器磁贴启动 + PowerShell 集成 | 默认不启用（由 WinRE 原生管理，避免语义冲突） |
| **Maintenance OS** | `linux` (`role="maintenance"`) | 独立自包含内存盘 Linux，位于 `Tools` 子菜单 | 离线备份/恢复、SHA-256 回读校验、GPT 审计 | 不启用（纯内存恢复环境） |

---

## 规范文档套件（v1.0）

本规范采用 RFC 2119 语义（`MUST` / `SHOULD` / `MAY`）编写，中英双语术语对齐：

1. **[01 · 架构与声明式引导清单](spec/v1.0/01-architecture-and-manifest.md)** — ESP 目录契约、零侵入分区不变量、`armboot.toml` 规范与机器校验 Schema（[`schema/armboot.v1.schema.json`](schema/armboot.v1.schema.json)）。
2. **[02 · 启动控制 ABI 与防死循环健康守卫](spec/v1.0/02-boot-control-and-health-guard.md)** — `ONE_SHOT` 原子消费、`DEFAULT` 持久语义、PMIC SDAM v2 字节级编码、通用 64 字节控制块格式、以及预启动与系统内双层防变砖状态机。
3. **[03 · 图形启动选择器与多模态输入规范](spec/v1.0/03-picker-ui-and-input.md)** — GOP 帧缓冲布局、HiDPI 定点无浮点渲染、音量/电源/USB/Pogo 键盘与触控映射、强制外设交接卸载与静默快启。
4. **[04 · 跨系统切换器 API 与集成规范](spec/v1.0/04-cross-os-switcher-api.md)** — 统一 `armbootctl` CLI、结构化 JSON 输出、退出码契约以及 macOS / Linux / Android / Windows / Maintenance OS 平台集成要求。
5. **[05 · 安全模型与一致性认证体系](spec/v1.0/05-security-and-conformance.md)** — SHA-256 载荷校验、可选 Ed25519 / AVB 信任链、出厂分区不可篡改约束，以及三级一致性认证标准（Level 1 / Level 2 / Level 3）。
6. **[06 · 跨 OS 启动磁盘辅助面板规范](spec/v1.0/06-startup-disk-api.md)** — 统一权限分离模型、`armbootctl --json` IPC 契约、Dry-Run 与读回验证双重写入流程、macOS / Linux / Windows 集成指南。

---

## 参考工具、C11 核心库与一致性测试

本仓库同时提供**零 libc 依赖的纯独立 C11 核心库 + 原生 `armbootctl` CLI**，以及零第三方依赖的 Python 3.11+ 验证工具与跨语言位精确（Bit-Exact）一致性测试套件：

```bash
# 1. 一键运行：独立 C11 编译检查 + ASan/UBSan C11 测试（含图形选择器状态机一致性测试）+ 50 项 Python/C 位精确一致性测试
make test

# 2. 使用原生 C11 armbootctl（支持 sdam-v2 与 64B OABCv1 esp-file 后端）
./build/armbootctl --backend sdam-v2 --mock-byte 0xE3 --mock-guard 0x51 --json status
./build/armbootctl --backend esp-file --state-file /tmp/control.bin --json next ubuntu

# 3. 校验多系统引导清单（Schema + 语义不变量）
python3 tools/armboot_validate.py examples/armboot-arm64-tablet.toml
python3 tools/armboot_validate.py examples/armboot-minimal.toml --json

# 4. 运行 Spec 02 启动控制与防死循环状态机模拟器
python3 tools/bootctl_sim.py flag-apply --old 0x00 --req once-ubuntu
python3 tools/bootctl_sim.py guard-sim --sequence fail,fail,fail --has-rollback --usb
python3 tools/bootctl_sim.py guard-sim --sequence fail,fail,fail --has-rollback --battery-mv 3450 --usb

# 5. 运行 Spec 06 启动磁盘辅助面板参考 TUI（交互式；自动化场景可用 --non-interactive 从 stdin 脚本化命令）
python3 tools/startup_disk_tui.py --armbootctl ./build/armbootctl --backend esp-file --state-file /tmp/control.bin
printf 'status\nnext ubuntu\n' | python3 tools/startup_disk_tui.py --armbootctl ./build/armbootctl --backend esp-file --state-file /tmp/control.bin --non-interactive

# 6. 端到端生命周期一致性套件（ONE_SHOT / DEFAULT / 守卫升级全生命周期模拟）
make e2e

# 7. 打包发布产物并校验 tarball 完整性（staging + tar.gz + SHA256SUMS + --check）
scripts/package-release.sh
scripts/package-release.sh --check
```

- 纯独立 C11 核心头文件：[`include/openarmboot/bootflag.h`](include/openarmboot/bootflag.h) · [`bootguard.h`](include/openarmboot/bootguard.h) · [`oabc_v1.h`](include/openarmboot/oabc_v1.h) · [`manifest.h`](include/openarmboot/manifest.h)
- C11 参考库与 CLI：[`src/core/oab_core.c`](src/core/oab_core.c) · [`src/armbootctl/armbootctl.c`](src/armbootctl/armbootctl.c) · [`Makefile`](Makefile)
- 独立 EDK II Package：[`edk2/OpenArmBootPkg/README.md`](edk2/OpenArmBootPkg/README.md)（独立 EDK II Package：`OpenArmBootPickerLib` 硬件无关启动选择器状态机 + `OpenArmBootApp` + 集成指南）
- Python 校验器与模拟器：[`tools/armboot_validate.py`](tools/armboot_validate.py) · [`tools/bootctl_sim.py`](tools/bootctl_sim.py)
- 启动磁盘辅助面板参考 TUI：[`tools/startup_disk_tui.py`](tools/startup_disk_tui.py)（Spec 06 零依赖参考实现，支持 `--non-interactive` 脚本模式）
- 自动化一致性测试：[`tests/c/test_core_c11.c`](tests/c/test_core_c11.c) · [`tests/c/test_picker_c11.c`](tests/c/test_picker_c11.c) · [`tests/test_conformance_v1.py`](tests/test_conformance_v1.py) · [`tests/test_c_parity.py`](tests/test_c_parity.py) · [`tests/test_startup_disk_tui.py`](tests/test_startup_disk_tui.py)
- 清单示例：[`examples/armboot-arm64-tablet.toml`](examples/armboot-arm64-tablet.toml) · [`examples/armboot-minimal.toml`](examples/armboot-minimal.toml)

---

## 板级 BSP 集成套件与配套交付（`v1.0.0-rc1` 新增）

- **板级 BSP 参考集成套件 `boards/`**：[`boards/template/README.md`](boards/template/README.md)（最小模板）· [`boards/generic-uefi-esp/README.md`](boards/generic-uefi-esp/README.md)（通用 UEFI ESP 后端）· [`boards/qualcomm-sdam-v2/README.md`](boards/qualcomm-sdam-v2/README.md)（SDAM v2 后端）；总入口见 [`docs/INTEGRATION-GUIDE.md`](docs/INTEGRATION-GUIDE.md)，一致性认证与徽章见 [`docs/CONFORMANCE.md`](docs/CONFORMANCE.md)。
- **macOS SwiftUI 启动磁盘辅助面板**：[`apps/macos-startup-disk/README.md`](apps/macos-startup-disk/README.md)（SwiftPM 工程，`armbootctl --json` 客户端）。
- **端到端生命周期套件**：[`tests/e2e/test_e2e_lifecycle.py`](tests/e2e/test_e2e_lifecycle.py)（经 `make e2e` 运行），模拟契约见 [`docs/E2E-SIM.md`](docs/E2E-SIM.md)。
- **发布打包与流水线**：`scripts/package-release.sh`（tarball + `SHA256SUMS` + `--check`）与 [`.github/workflows/release.yml`](.github/workflows/release.yml)（`v*` tag 触发发布）。

---

## 演进路线与解耦发布计划

关于如何将真机验证过的预启动选择器、UEFI 图形菜单、SDAM 驱动与 macOS 启动磁盘应用从现有单板工程平滑抽离并发布为独立可构建产物（`v0.1.0` -> `v1.0.0`），请参阅：

Phase 4（`v1.0.0-rc1`）交付今日完成：板级 BSP 参考集成套件（`boards/`）、macOS SwiftUI 启动磁盘辅助面板（`apps/macos-startup-disk/`）、端到端生命周期一致性套件（`make e2e`）、发布打包脚本（`scripts/package-release.sh`）与 `v*` tag 发布流水线均已落地，`v1.0.0-rc1` 具备 GA 候选资格。`v1.0.0` GA 遗留项：QEMU `virt` / 真固件端到端启动验证、更多板级 BSP、Level 3 全量实机认证（至少 2 款硬件平台）、线协议/Schema/JSON 契约冻结与带签名 SHA-256 + SBOM 的产物包——按路线图在 GA 前收口。

- **[代码抽离、许可证审计与发布路线图（Phase 2 · `v0.3.0` → Phase 4 · `v1.0.0-rc1`）](docs/EXTRACTION-PLAN.md)**

---

## 许可证

- 代码、工具、JSON Schema 与参考实现：[**BSD-2-Clause-Patent**](LICENSE)（与 EDK II / Project Mu / UEFI 生态完全兼容）。
- 规范文档与设计文档（`spec/`、`docs/`）：**CC-BY-4.0**（详见 [`LICENSE`](LICENSE)）。
