# OpenMultiBoot Phase 2 · Extraction, Licensing Audit & Release Roadmap

> 本文档定义将 `UniXNU-piano`（SM8750 平板多系统参考工程）中经实机验证的多系统引导组件平滑抽离、硬件解耦并打包发布为 `OpenMultiBoot` 独立可构建产物（`v0.1.0` -> `v1.0.0`）的完整工程计划。

---

## 1. 源组件清点与许可证边界审计 (Component & License Audit)

对参考工程 `UniXNU-piano` 现有代码进行的只读许可证审计确认：**所有多系统引导、图形选择器、预启动控制编解码与切换器核心均为 `BSD-2-Clause-Patent`**，可直接无障碍迁移至 `OpenMultiBoot`，而 GPL-2.0-or-later 的板级内核驱动则严格保留在接口边界之外作为平台适配层。

| 参考工程组件 | 现有 SPDX 许可证 | 目标路径 (`OpenMultiBoot`) | 解耦重构要点 |
| --- | --- | --- | --- |
| `firmware/selector/{bootflag.h,bootguard_sdam.h,selector_fdt.h,selector.c}` | `BSD-2-Clause-Patent` | `src/selector/` | 将 `bootflag.h` 与 `bootguard_sdam.h` 抽离为纯 C99/C11 零依赖公共头文件库 `include/openmultiboot/`；将 SM8750 SPMI MMIO 地址（`0x0C400000`）抽离至 `boards/qcom-sm8750/spmi_platform.h` |
| `firmware/bootmenu/{apple_picker.*,uefi_picker_glue.*,uefi_picker_disk_detect.*,uefi_picker_record.*,piano_tools_logic.h,pogo_uefi_kb.*}` | `BSD-2-Clause-Patent` | `src/picker/` | 去品牌化重命名为 `omb_picker_*`；保持 `-mno-implicit-float -mgeneral-regs-only` 与零堆分配保证；仅内置中性几何矢量图标，保留 `--icon-dir` 构建期外部覆盖接口 |
| `firmware/patches/unixnu/0003..0011` (BootFlag / Picker / Pogo / Guard / Tools / Windows Tile) | `BSD-2-Clause-Patent` | `src/uefi-pkg/OpenMultiBootPkg/` | 从针对 `UniXNULib` 的补丁系列演进为独立 EDK II / Project Mu Package (`OpenMultiBootPkg.dec` + `OpenMultiBootDxe.inf`)，同时支持解析 `multiboot.toml` 与兼容 `unixnu.toml` |
| `tooling/switch/{bootflag.sh,pack-selector.py}` + `tooling/{android,ubuntu}/piano-boot/` | `BSD-2-Clause-Patent` | `src/cli/multibootctl/` & `src/packer/` | 统一升级为符合 [Spec 04](../spec/v1.0/04-cross-os-switcher-api.md) 的 `multibootctl`（支持 `sdam-v2` / `uefi-nvram` / `pstore` / `esp-file` 与 `--json` 输出） |
| `userland/piano-startup-disk/` (SwiftUI + `StartupDiskCore`) | `BSD-2-Clause-Patent` | `src/switchers/macos-startup-disk/` | 剥离板级硬编码名称，改为读取 `multiboot.toml` + 调用标准 `multibootctl --json`；保留只读 ESP 探测、二次确认与零内置提权设计 |
| XNU 内核看门狗/重启原因守卫（k27 patches `0063`/`0069`/`0080`） | `BSD-2-Clause-Patent` (patches) | `src/os-adapters/xnu-guard/` | 以独立补丁集与策略头文件发布（不夹带 Apple XNU 源码） |
| `package/PianoDwc3` (macOS sysctl 后端) 等板级 kext | `GPL-2.0-or-later` | **保留在板级 BSP 仓库** | 通过标准 `sysctl` / 字符设备接口契约对接 `multibootctl`，确保 `OpenMultiBoot` 主仓库维持纯粹的 `BSD-2-Clause-Patent` + `CC-BY-4.0` 许可证边界 |

---

## 2. 硬件无关抽象层设计 (Hardware-Agnostic Abstraction)

为使 `OpenMultiBoot` 可直接落地于高通 Snapdragon（SM8550/SM8650/SM8750/X1E）、MediaTek、Apple Silicon Linux、RK3588 与标准 UEFI ARM64/x86_64 PC，Phase 2 引入三组轻量级 C11 平台接口（Board HAL）：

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

### Phase 1 · `v0.1.0` — Standard Foundation（当前已完成）
- [x] 发布完整五册 RFC-2119 行业标准规范（`spec/v1.0/01..05`）
- [x] 发布机器校验 `schema/multiboot.v1.schema.json` 与参考多系统清单
- [x] 发布零依赖 Python 参考校验器（`tools/multiboot_validate.py`）与 Spec 02 全状态机模拟器（`tools/bootctl_sim.py`）
- [x] 发布自动化一致性测试套件（`tests/test_conformance_v1.py`，100% PASS）

### Phase 2 · `v0.3.0` — Core C Libraries & Host-Tested Reference Implementation（核心已完成）
- [x] 将 `bootflag.h`、`bootguard.h`（含 48 B Decision Record）、64 B `OMBCv1` 控制块（`ombc_v1.h`）与 `manifest.h` 抽离至 `include/openmultiboot/`（零 libc 纯独立 C11 头文件库）
- [x] 发布纯独立 C11 核心库 `src/core/omb_core.c`（`libopenmultiboot.a`）、原生 C11 `src/multibootctl/multibootctl.c`（支持 `sdam-v2` 与 `esp-file` 后端 + 读回校验 + Spec 04 JSON 输出）与 `Makefile`
- [x] 上线跨语言位精确一致性测试（`tests/c/test_core_c11.c` ASan/UBSan + `tests/test_c_parity.py` 256×10 穷举比对）与 GitHub Actions CI（`.github/workflows/ci.yml`）
- [ ] 下一步（`v0.4.0`）：抽离无堆分配定点图形渲染器 `src/picker/` 与无重定位 AArch64 预启动选择器 `src/selector/`

### Phase 3 · `v0.6.0` — Standalone EDK II Package & Cross-OS `multibootctl`
- [ ] 发布独立 `OpenMultiBootPkg`（兼容 EDK II / Project Mu），原生解析 `multiboot.toml` 并保持 `unixnu.toml` 兼容发现
- [ ] 发布跨平台 `multibootctl`（Linux/Android/macOS/Windows ARM64）与 `systemd` 健康确认模板包（`.deb` / Magisk `.zip` / `.pkg`）
- [ ] 抽离去品牌化 macOS SwiftUI `OpenMultiBoot Startup Disk.app` 并补充单元测试
- [ ] 提供首个参考板级支持包 `boards/qcom-sm8750-reference/` 与 QEMU `virt` ARM64 自动化端到端启动测试（无需真机即可在 CI 验证完整 Level 2/3 流程）

### Phase 4 · `v1.0.0` — Production GA & Conformance Certification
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
