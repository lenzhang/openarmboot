# OpenMultiBoot Phase 2 · Extraction, Licensing Audit & Release Roadmap

> 本文档定义将 Qualcomm-class ARM64 平板多系统参考工程中经实机验证的多系统引导组件平滑抽离、硬件解耦并打包发布为 `OpenMultiBoot` 独立可构建产物（`v0.1.0` -> `v1.0.0`）的完整工程计划。

---

## 1. 源组件清点与许可证边界审计 (Component & License Audit)

对参考工程现有代码进行的只读许可证审计确认：**所有多系统引导、图形选择器、预启动控制编解码与切换器核心均为 `BSD-2-Clause-Patent`**，可直接无障碍迁移至 `OpenMultiBoot`，而 GPL-2.0-or-later 的板级内核驱动则严格保留在接口边界之外作为平台适配层。

| 参考工程组件 | 现有 SPDX 许可证 | 目标路径 (`OpenMultiBoot`) | 解耦重构要点 |
| --- | --- | --- | --- |
| `firmware/selector/{bootflag.h,bootguard_sdam.h,selector_fdt.h,selector.c}` | `BSD-2-Clause-Patent` | `src/selector/` | 将 `bootflag.h` 与 `bootguard_sdam.h` 抽离为纯 C99/C11 零依赖公共头文件库 `include/openmultiboot/`；将平台专用 SPMI MMIO 地址（`0x0C400000`）抽离至 `boards/qcom-arm64-reference/spmi_platform.h` |
| `firmware/bootmenu/{apple_picker.*,uefi_picker_glue.*,uefi_picker_disk_detect.*,uefi_picker_record.*,tools_logic.h,pogo_uefi_kb.*}` | `BSD-2-Clause-Patent` | `src/picker/` | 去品牌化重命名为 `omb_picker_*`；保持 `-mno-implicit-float -mgeneral-regs-only` 与零堆分配保证；仅内置中性几何矢量图标，保留 `--icon-dir` 构建期外部覆盖接口 |
| `firmware/patches/xnu/0003..0011` (BootFlag / Picker / Pogo / Guard / Tools / Windows Tile) | `BSD-2-Clause-Patent` | `edk2/OpenMultiBootPkg/` | 从针对 XNU 平台库的补丁系列演进为独立 EDK II / Project Mu Package (`OpenMultiBootPkg.dec`/`.dsc` + CoreLib / PickerLib / App)；清单由平台侧提供解析后的 `struct omb_manifest`（包内暂不含 TOML 解析器） |
| `tooling/switch/{bootflag.sh,pack-selector.py}` + `tooling/{android,ubuntu}/multiboot-boot/` | `BSD-2-Clause-Patent` | `src/cli/multibootctl/` & `src/packer/` | 统一升级为符合 [Spec 04](../spec/v1.0/04-cross-os-switcher-api.md) 的 `multibootctl`（支持 `sdam-v2` / `uefi-nvram` / `pstore` / `esp-file` 与 `--json` 输出） |
| `userland/startup-disk/` (SwiftUI + `StartupDiskCore`) | `BSD-2-Clause-Patent` | `src/switchers/macos-startup-disk/` | 剥离板级硬编码名称，改为读取 `multiboot.toml` + 调用标准 `multibootctl --json`；保留只读 ESP 探测、二次确认与零内置提权设计 |
| XNU 内核看门狗/重启原因守卫（k27 patches `0063`/`0069`/`0080`） | `BSD-2-Clause-Patent` (patches) | `src/os-adapters/xnu-guard/` | 以独立补丁集与策略头文件发布（不夹带 Apple XNU 源码） |
| `package/Dwc3` (macOS sysctl 后端) 等板级 kext | `GPL-2.0-or-later` | **保留在板级 BSP 仓库** | 通过标准 `sysctl` / 字符设备接口契约对接 `multibootctl`，确保 `OpenMultiBoot` 主仓库维持纯粹的 `BSD-2-Clause-Patent` + `CC-BY-4.0` 许可证边界 |

---

## 2. 硬件无关抽象层设计 (Hardware-Agnostic Abstraction)

为使 `OpenMultiBoot` 可直接落地于 Qualcomm-class ARM64 平台、MediaTek、Apple Silicon Linux、RK3588 与标准 UEFI ARM64/x86_64 PC，Phase 2 引入三组轻量级 C11 平台接口（Board HAL）：

1. **`omb_control_ops`（启动控制与守卫后端接口）**：
   - `read_control()` / `write_control_verified()` / `read_guard()` / `write_guard_verified()`
   - 内置实现：`backend_sdam_v2.c`（Qualcomm SPMI/nvmem）、`backend_uefi_nvram.c`（标准 UEFI Runtime Variable 64B `OMBCv1`）、`backend_esp_file.c`（通用 FAT32 控制文件）。
2. **`omb_input_ops`（多模态输入与强制卸载接口）**：
   - 统一封装 `EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL`、硬件按键（PMIC PON / GPIO）、绝对指针触控与 I2C/Pogo 键盘覆盖件；
   - 强制要求实现 `teardown_mandatory()`，失败即阻断 OS 交接（[Spec 03 §5.2](../spec/v1.0/03-picker-ui-and-input.md#52-外设总线强制交接卸载协议-mandatory-peripheral-teardown)）。
3. **`omb_power_ops`（电源与电池安全接口）**：
   - `is_usb_present()`、`read_battery_mv()`、`set_bootloader_reason()`、`cold_reset()`、`shutdown()`
   - 供预启动防死循环守卫在 2 次失败后精确执行“插线且电量充足进 Fastboot / 离电或低电安全关机”。

---

## 3. 里程碑与发布路线图 (`v0.1.0` -> `v1.0.0`)

### v0.6.0 交付摘要 (v0.6.0 Release Notes)

Phase 3 `v0.6.0` 已交付三组产物：

1. **独立去品牌化 EDK II Package** [`edk2/OpenMultiBootPkg/`](../edk2/OpenMultiBootPkg/README.md)：`OpenMultiBootPkg.dec`/`.dsc`（BSD-2-Clause-Patent，零厂商标识符）、`OpenMultiBootCoreLib`（包装 `include/openmultiboot/` + `src/core/omb_core.c` 的纯独立 C11 核心）、硬件无关 `OpenMultiBootPickerLib` 状态机、`OpenMultiBootApp` 瘦 UEFI 应用与集成 README；`-mgeneral-regs-only`、零 libc 依赖（由 `nm -u` 独立编译检查强制）。
2. **主机侧 picker 一致性测试** `tests/c/test_picker_c11.c`：20 个测试函数（ASan/UBSan、mock UI/backend vtable，无需 EDK II 源码树；含专家评审修复后的 10 组回归钉测试），`make test` 现包含 `test-picker`，`test-freestanding` 同时证明 picker 库零 libc。
3. **跨 OS 启动磁盘配套规范与参考工具**：[Spec 06](../spec/v1.0/06-startup-disk-api.md)（OMB-SPEC-006）与零依赖参考 TUI [`tools/startup_disk_tui.py`](../tools/startup_disk_tui.py)，配套 `tests/test_startup_disk_tui.py`（15 项 conformance 测试，fake `multibootctl` harness）。

测试总量：Python unittest 套件 50 项（既有 35 项 + 新增 15 项 TUI conformance）；C 侧既有核心套件 + 20 个 picker 状态机测试函数，全部运行于 ASan/UBSan；CI 新增显式 "Picker state-machine host tests (ASan/UBSan)" 步骤运行 `make test-picker`。

### Phase 1 · `v0.1.0` — Standard Foundation（当前已完成）
- [x] 发布完整五册 RFC-2119 行业标准规范（`spec/v1.0/01..05`）
- [x] 发布机器校验 `schema/multiboot.v1.schema.json` 与参考多系统清单
- [x] 发布零依赖 Python 参考校验器（`tools/multiboot_validate.py`）与 Spec 02 全状态机模拟器（`tools/bootctl_sim.py`）
- [x] 发布自动化一致性测试套件（`tests/test_conformance_v1.py`，100% PASS）

### Phase 2 · `v0.3.0` — Core C Libraries & Host-Tested Reference Implementation（核心已完成）
- [x] 将 `bootflag.h`、`bootguard.h`（含 48 B Decision Record）、64 B `OMBCv1` 控制块（`ombc_v1.h`）与 `manifest.h` 抽离至 `include/openmultiboot/`（零 libc 纯独立 C11 头文件库）
- [x] 发布纯独立 C11 核心库 `src/core/omb_core.c`（`libopenmultiboot.a`）、原生 C11 `src/multibootctl/multibootctl.c`（支持 `sdam-v2` 与 `esp-file` 后端 + 读回校验 + Spec 04 JSON 输出）与 `Makefile`
- [x] 上线跨语言位精确一致性测试（`tests/c/test_core_c11.c` ASan/UBSan + `tests/test_c_parity.py` 256×10 穷举比对）与 GitHub Actions CI（`.github/workflows/ci.yml`）
- [ ] 下一步（`v0.4.0`）：抽离无堆分配定点图形渲染器 `src/picker/` 与无重定位 AArch64 预启动选择器 `src/selector/`；其中图形选择器渲染器抽离已被 Phase 3 先行落地的硬件无关选择器状态机（`OpenMultiBootPickerLib`，随 EDK II Package 发布）取代，渲染器本体抽离与 Phase 4 前置并列，仍为后续工作

### Phase 3 · `v0.6.0` — Standalone EDK II Package & Cross-OS Startup Disk Companion（已完成核心交付）
- [x] 发布独立去品牌化 `OpenMultiBootPkg`（EDK II / Project Mu 兼容骨架）：`OpenMultiBootCoreLib` 包装纯独立 C11 核心、硬件无关 `OpenMultiBootPickerLib` 状态机（`OMB_UI_OPS`/`OMB_BACKEND_OPS` 双 vtable 解耦，严格一次性消费、`0x00→0x51→0x56→0x58` 防死循环提交先于 `LoadImage/StartImage`、低电 `< 3600 mV` 安全关机覆写）、`OpenMultiBootApp` 应用与集成 README；清单由平台侧提供解析后的 `multiboot.toml` 结构（包内暂不含 TOML 解析器）
- [x] 主机侧 `tests/c/test_picker_c11.c` ASan/UBSan 状态机一致性测试（20 组场景：含 `0x51→0x56→0x58` 防死循环升级链与低电关机覆写、OMBCv1 缺失/损坏严格拒绝、SDAM v2 flavor 往返、守卫提交先于启动，以及针对独立专家评审修复项的 10 组回归钉测试——外来/损坏单元零写入、清单默认回退、动作项一次性自动分发、手动确认凌驾预武装停机、TICK 不取消倒计时、SDAM 外来守卫字节拒写、守卫提交失败永不启动、消费写失败回退默认、槽位释放与会话中和）接入 `make test` 与 CI
- [x] 发布 [Spec 06 · 跨 OS 启动磁盘辅助面板规范](../spec/v1.0/06-startup-disk-api.md)（权限分离、`multibootctl --json` JSON IPC 契约、强制 Dry-Run + 读回验证、退出码 0..5 UI 行为契约、macOS / Linux / Windows 集成指南）与零依赖参考 TUI [`tools/startup_disk_tui.py`](../tools/startup_disk_tui.py)（交互式 + `--non-interactive` 脚本模式，15 项 conformance 测试）
- [ ] 发布跨平台 `multibootctl`（Linux/Android/macOS/Windows ARM64）与 `systemd` 健康确认模板包（`.deb` / Magisk `.zip` / `.pkg`）
- [x] 抽离去品牌化 macOS SwiftUI `OpenMultiBoot Startup Disk.app`（已由 Phase 4 `v1.0.0-rc1` 交付：`apps/macos-startup-disk/` SwiftPM 工程，`multibootctl --json` 客户端；`v0.6.0` 先交付 Spec 06 契约 + Python 参考 TUI）
- [x] 提供首个参考板级支持包（已由 Phase 4 `v1.0.0-rc1` 交付 `boards/` 集成套件：`template` / `generic-uefi-esp` / `qualcomm-sdam-v2`，取代原单一 `boards/qcom-arm64-reference/` 命名）；QEMU `virt` ARM64 自动化端到端启动测试（无需真机即可在 CI 验证完整 Level 2/3 流程）仍为 GA 遗留项，今日先以模拟生命周期套件（`make e2e`）收口
- 下一步：剩余未交付内容（跨平台 `multibootctl` 产物包 `.deb` / Magisk `.zip` / `.pkg`、QEMU/真固件端到端启动测试）为 `v1.0.0` Level 3 全量实机认证的前置条件，须在 GA 之前落地；其余前置条件（SwiftUI 启动磁盘应用、板级 BSP 集成套件）已在 `v1.0.0-rc1` 完成。

### Phase 4 · `v1.0.0-rc1` — Release Packaging & rc1 Readiness（今日已完成）
- [x] 板级 BSP 参考集成套件 `boards/`：`template` 最小可复制模板、`generic-uefi-esp` 通用 UEFI ESP 后端参考、`qualcomm-sdam-v2` Qualcomm PMIC SDAM v2 后端参考，配套集成指南 `docs/INTEGRATION-GUIDE.md` 与一致性徽章认证文档 `docs/CONFORMANCE.md`
- [x] 去品牌化 macOS SwiftUI 启动磁盘辅助面板 `apps/macos-startup-disk/`（SwiftPM 工程，按 Spec 06 经 `multibootctl --json` IPC 实现只读探测、Dry-Run 与读回验证双重写入）
- [x] 端到端生命周期一致性套件 `tests/e2e/test_e2e_lifecycle.py` 与 `make e2e`：模拟 `ONE_SHOT` 原子消费、`DEFAULT` 持久切换、守卫升级链与回退的完整 Level 2/3 生命周期（模拟契约见 `docs/E2E-SIM.md`）
- [x] 发布打包 `scripts/package-release.sh`：`make clean && make lib cli` 后组装 `dist/openmultiboot-<version>/`（产物 + `spec/`/`schema/`/`tools/`/`examples/`/`boards/`/`docs/`/`apps/` 源码 + 治理文件），产出 `<version>-<os>-<arch>.tar.gz` + `SHA256SUMS`，`--check` 解包校验
- [x] `v*` tag 触发的 GitHub Actions 发布流水线 `.github/workflows/release.yml`（双 OS 测试与打包 → GitHub Release + `CONFORMANCE-REPORT.txt`）
- [x] 发布治理文件：`VERSION`（`1.0.0-rc1`）、`CHANGELOG.md` / `CHANGELOG.en.md`、`CONTRIBUTING.md`、`SECURITY.md`、`CODE_OF_CONDUCT.md`
- 下一步：以下 `v1.0.0` GA 收口项（线协议冻结、Level 3 实机认证、签名/SBOM 产物包）以及 QEMU/真固件端到端验证与更多板级 BSP，须在 GA 之前落地。

### Phase 5 · `v1.0.0` — Production GA & Conformance Certification（GA 收口，承接 `v1.0.0-rc1` 之后的遗留项）
- [ ] QEMU `virt` ARM64 / 真固件端到端启动自动化验证与更多板级 BSP（在 `make e2e` 模拟套件之上补齐无需真机的 CI 全链路验证）
- [ ] 完成至少 2 款不同硬件平台（1 款 Qualcomm ARM64 平板 + 1 款标准 UEFI ARM64/QEMU 平台）的 Level 3 全量实机认证报告
- [ ] 冻结 v1.0 线协议、JSON Schema 与 `multibootctl` JSON 输出契约
- [ ] 发布带签名 SHA-256 校验和与 SBOM 的 GitHub Release 产物包：
  - `openmultiboot-spec-v1.0.tar.gz`（规范 + Schema + 一致性测试套件）
  - `openmultiboot-uefi-aarch64-v1.0.tar.gz`（通用 `OpenMultiBoot.efi` + `Shell.efi` 集成指引）
  - `openmultibootctl-v1.0-{linux-arm64,macos-arm64,android-arm64,windows-arm64}.tar.gz`

---

## 4. 开源卫生与发布前门禁清单 (Release Hygiene Gates)

每次打 Tag 或对外发布前，CI `MUST` 自动通过以下四项零容忍门禁：

1. **一致性测试 100% 通过**：`python3 -m unittest discover -s tests -v` 与 C 侧 ASan/UBSan 测试全绿；
2. **隐私与专有资产零泄露**：扫描全仓库确保 0 私人绝对路径、0 真实设备序列号、0 Wi-Fi 凭证/密钥、0 第三方专有固件或受版权保护的品牌图标；
3. **文档零断链**：校验所有 Markdown 相对路径链接均指向真实存在的文件；
4. **SPDX 许可证合规**：仓库内每个源码文件头部携带明确 `SPDX-License-Identifier`，确保 `BSD-2-Clause-Patent` 与 `CC-BY-4.0` 边界清晰无污染。
