# 变更日志 (Changelog)

本文件记录 OpenMultiBoot 各版本的重要变更，格式遵循
[Keep a Changelog](https://keepachangelog.com/zh-CN/1.1.0/)，
版本号遵循 [语义化版本](https://semver.org/lang/zh-CN/)。
英文对照版见 [`CHANGELOG.en.md`](CHANGELOG.en.md)。

> 说明：各测试套件的用例数量随交付持续增长，因此新版本条目只列套件名、不列总量；
> 历史条目保留当次发布时的实测计数。

## [1.0.0-rc1] - 2026-12-02

Phase 4 · 发布打包与 `v1.0.0` GA 候选（Release Packaging & rc1 Readiness），在 `v0.6.0` 基线（commit `2235d86`）之上完成。

### Added
- **板级 BSP 参考集成套件 `boards/`**：`boards/template/` 最小可复制模板、`boards/generic-uefi-esp/` 通用 UEFI ESP 后端参考、`boards/qualcomm-sdam-v2/` Qualcomm PMIC SDAM v2 后端参考；配套集成指南 [`docs/INTEGRATION-GUIDE.md`](docs/INTEGRATION-GUIDE.md) 与一致性徽章认证路径 [`docs/CONFORMANCE.md`](docs/CONFORMANCE.md)。
- **macOS SwiftUI 启动磁盘辅助面板 `apps/macos-startup-disk/`**：SwiftPM 原生工程，按 [Spec 06](spec/v1.0/06-startup-disk-api.md) 通过 `multibootctl --json` 契约实现只读 ESP 探测、强制 Dry-Run 与读回验证双重写入，零内置提权。
- **端到端生命周期一致性套件 `tests/e2e/test_e2e_lifecycle.py`** 与 `make e2e` 目标：模拟 `ONE_SHOT` 原子消费、`DEFAULT` 持久切换、防死循环守卫升级链与回退的全生命周期（模拟契约见 [`docs/E2E-SIM.md`](docs/E2E-SIM.md)）。
- **发布打包脚本 `scripts/package-release.sh`**：`make clean && make lib cli` 后组装 `dist/openmultiboot-<version>/` 暂存目录（`bin/multibootctl`、`lib/libopenmultiboot.a`、公共头文件、`spec/`、`schema/`、`tools/`、`examples/`、`boards/`、`docs/`、`apps/macos-startup-disk/` 源码与顶层治理文件），产出 `dist/openmultiboot-<version>-<os>-<arch>.tar.gz` 与 `SHA256SUMS`；`--check` 模式解包校验关键产物、SHA-256 与 `VERSION` 一致性。
- **GitHub Actions 发布流水线 `.github/workflows/release.yml`**：`v*` tag 触发，跨 ubuntu/macos 双 OS 先测试后打包，上传 tarball + `SHA256SUMS` 产物，聚合创建 GitHub Release 并随附 `CONFORMANCE-REPORT.txt`（`make test` + 清单校验输出）。
- **发布治理文件**：`VERSION`（`1.0.0-rc1`）、`CHANGELOG.md` / `CHANGELOG.en.md`、`CONTRIBUTING.md`、`SECURITY.md`、`CODE_OF_CONDUCT.md`。

### Changed
- `README.md` / `README.en.md` 更新至 `v1.0.0-rc1` 状态：新增板级 BSP 集成套件、macOS SwiftUI 辅助面板与端到端生命周期套件条目，快速上手补充 `make e2e` 与 `scripts/package-release.sh --check`。
- `docs/EXTRACTION-PLAN.md` 路线图：Phase 4（`v1.0.0-rc1`）交付项标记完成，GA 遗留项收敛为 QEMU/真固件端到端验证、更多板级 BSP、签名与 SBOM。
- `.gitignore` 增补 `apps/macos-startup-disk/.build/` 与 `apps/macos-startup-disk/*.xcodeproj`。

### Verified
- **发布套件**：`scripts/package-release.sh` 与 `--check` 在 macOS (arm64) 实测通过——tarball 结构、SHA-256 记录值、解包后关键文件（CLI 可执行、静态库、公共头文件、Spec 06、Schema、`VERSION`）逐项校验通过。
- **测试套件**（数量持续增长，此处只列套件名）：`make test`（独立 C11 零 libc 编译检查、ASan/UBSan C 核心与 picker 状态机套件、Python 一致性 / 位精确 / 启动磁盘 TUI 套件）、`make e2e`（端到端生命周期套件）、`tools/multiboot_validate.py` 对 `examples/` 全部清单的 Schema + 语义校验、CI 隐私与 Markdown 链接审计。

## [0.6.0] - 2026-12-02

Phase 3 · 独立 EDK II Package 与跨 OS 启动磁盘配套（commit `2235d86`）。

### Added
- 独立去品牌化 EDK II Package [`edk2/OpenMultiBootPkg/`](edk2/OpenMultiBootPkg/README.md)：`OpenMultiBootCoreLib`（包装纯独立 C11 核心）、硬件无关 `OpenMultiBootPickerLib` 启动选择器状态机（`OMB_UI_OPS`/`OMB_BACKEND_OPS` 双 vtable 解耦）、`OpenMultiBootApp` 瘦 UEFI 应用与集成 README；零 libc、`-mgeneral-regs-only`。
- [Spec 06 · 跨 OS 启动磁盘辅助面板规范](spec/v1.0/06-startup-disk-api.md)（权限分离、`multibootctl --json` IPC 契约、强制 Dry-Run + 读回验证、退出码 UI 行为契约）与零依赖参考 TUI [`tools/startup_disk_tui.py`](tools/startup_disk_tui.py)（含 `--non-interactive` 脚本模式）。
- `tests/c/test_picker_c11.c` picker 状态机一致性测试（ASan/UBSan、mock vtable，无需 EDK II 源码树）与 `tests/test_startup_disk_tui.py` TUI conformance 测试。

### Changed
- `make test` 纳入 `test-picker`；`test-freestanding` 同时证明 picker 库零 libc；CI 新增显式 "Picker state-machine host tests (ASan/UBSan)" 步骤。

### Verified
- Python unittest 套件 50 项全绿（既有 35 项 + 新增 15 项 TUI conformance）；C 侧既有核心套件 + 20 个 picker 状态机测试函数 20/20 全绿，全部运行于 ASan/UBSan。
- 防死循环安全不变量钉测：守卫提交（`0x00→0x51→0x56→0x58`）严格先于 `LoadImage/StartImage`、低电（`< 3600 mV`）安全关机覆写、外来/损坏控制单元零写入拒写。

## [0.3.0] - 2026-12-02

Phase 2 · 纯独立 C11 核心库、原生 CLI 与 CI（commit `a47eff6`）。

### Added
- 零 libc 纯独立 C11 公共头文件库 [`include/openmultiboot/`](include/openmultiboot/bootflag.h)（`bootflag.h`、`bootguard.h` 含 48 B Decision Record、`ombc_v1.h` 64 B `OMBCv1` 控制块、`manifest.h`）。
- 纯独立 C11 参考库 `libopenmultiboot.a`（[`src/core/omb_core.c`](src/core/omb_core.c)）与原生 C11 `multibootctl` CLI（[`src/multibootctl/multibootctl.c`](src/multibootctl/multibootctl.c)，支持 `sdam-v2` / `esp-file` 后端 + 读回校验 + Spec 04 JSON 输出）与 [`Makefile`](Makefile)。
- 跨语言位精确一致性测试：`tests/c/test_core_c11.c`（ASan/UBSan）+ `tests/test_c_parity.py`（256×10 穷举比对）；GitHub Actions CI [`.github/workflows/ci.yml`](.github/workflows/ci.yml)。

### Changed
- `tools/multiboot_validate.py` 与模拟器对齐 C11 实现的位精确编码。

### Verified
- Python/C 位精确一致性 35/35 全绿；freestanding 编译 + `nm -u` 零 libc 符号检查通过；CI 在 ubuntu/macos 双 OS 矩阵运行。

## [0.1.0] - 2026-12-02

Phase 1 · 标准基座（commit `7b76481`）。

### Added
- 完整五册 RFC-2119 行业标准规范 `spec/v1.0/01..05`（架构与清单、启动控制 ABI 与守卫、图形选择器与输入、切换器 API、安全与一致性认证）。
- 机器校验 [`schema/multiboot.v1.schema.json`](schema/multiboot.v1.schema.json)（JSON Schema Draft 2020-12）与参考多系统清单 [`examples/`](examples/multiboot-minimal.toml)。
- 零依赖 Python 参考校验器 [`tools/multiboot_validate.py`](tools/multiboot_validate.py) 与 Spec 02 全状态机模拟器 [`tools/bootctl_sim.py`](tools/bootctl_sim.py)。
- 自动化一致性测试套件 [`tests/test_conformance_v1.py`](tests/test_conformance_v1.py)。

### Verified
- 一致性测试 28/28 全绿（100% PASS）。
