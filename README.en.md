# OpenArmBoot

[简体中文](README.md) | [English](README.en.md)

**An industry-standard, hardware-agnostic Multi-OS Bootloader Specification & Reference Toolkit for ARM64 / UEFI / mobile-PC devices.**

**Current release: `v1.0.0-rc1`** (Phase 4 / `v1.0.0` GA candidate; see [`CHANGELOG.en.md`](CHANGELOG.en.md) for the version history).

> **Trademark Notice**: Arm® is a registered trademark of Arm Limited (or its subsidiaries or affiliates) in the US and/or elsewhere. OpenArmBoot is an independent open-source project and is not affiliated with, sponsored by, or endorsed by Arm Limited. See [`NOTICE.md`](NOTICE.md).

OpenArmBoot defines a non-invasive, declarative, anti-bootloop-protected multi-OS boot architecture and cross-OS switching ABI. Grounded in production engineering proven on real Qualcomm-class ARM64 tablets running Android, macOS, Linux/Ubuntu, Windows ARM64, and a self-contained Maintenance OS side-by-side, OpenArmBoot standardizes multi-OS booting so device porters, firmware authors, and OS distributions can interoperate safely without risking bricked devices or drained batteries.

---

## Device Ports

| Device | On-device validation | Integration docs |
| --- | --- | --- |
| TypixDeck (Raspberry Pi CM5) | The built-in display and keyboard let you select a system before it mounts its root filesystem. Raspberry Pi OS, Ubuntu and Omarchy Pi booted from the same NVMe SSD. The picker defaults to Raspberry Pi OS after 30 seconds. | [TypixDeck integration guide](boards/raspberrypi-cm5/README.md#built-in-typixdeck-screen), [Omarchy handheld profile](boards/raspberrypi-cm5/omarchy/README.md) |
| Xiaomi Pad 8 Pro (`piano`, Snapdragon 8 Elite) | The UniXNU tablet reference implementation verified the firmware boot selector and a cold boot into macOS from internal storage. | [UniXNU device port](https://github.com/lenzhang/UniXNU-xiaomipad8pro) |

## UI Preview

**Graphical boot picker** (`OpenArmBootPkg` reference app: GOP volume cards, focus and countdown. Use the arrow keys to move, Enter to confirm and Esc for Options.)

![OpenArmBoot UEFI Boot Picker](docs/images/uefi-picker.png)

The [Options page](docs/images/graphical-options.png) exposes platform-supported actions. Run `make graphical-preview` to render both screens on the host. See the [graphical picker example](edk2/OpenArmBootPkg/README.md#graphical-picker-example).

**macOS Startup Disk companion panel** (`apps/macos-startup-disk/` native SwiftUI app: dry-run preflight + read-back-verified double write via the `armbootctl --json` contract; one-shot-only switching for unguarded OSes)

![macOS Startup Disk companion panel](docs/images/startup-disk-macos.png)

**`armbootctl` CLI + Spec 06 Startup Disk reference TUI** (real output from `tools/startup_disk_tui.py --non-interactive`: `esp-file` backend OABCv1 control block, one-shot write verified by fresh read-back)

![armbootctl CLI + Spec 06 TUI](docs/images/armbootctl-tui.png)

---

## Key Capabilities

- **Zero-Invasive Coexistence with Stock OS**: Preserves OEM firmware partitions, stock Android dynamic partitions, device-unique calibration partitions (`persist`/EFS), and `_b` slots untouched. All alternate OS payloads live inside a dedicated ESP and non-stock storage partitions.
- **Declarative Manifest (`armboot.toml`)**: Machine-verifiable against [`schema/armboot.v1.schema.json`](schema/armboot.v1.schema.json), supporting XNU/Darwin, Linux/EFI stub, generic UEFI loaders, auto-detected or pinned Windows ARM64, stock Android handoff actions, and maintenance/recovery payloads.
- **Atomic Cross-OS Boot Control ABI**: Cleanly separates **one-shot overrides (`ONE_SHOT`, atomically consumed and read-back verified before OS handoff)** from **persistent defaults (`DEFAULT`)**, over pluggable backends (PMIC SDAM v2 1-byte wire profile, UEFI NVRAM, pstore, or ESP control block) with strict ownership verification and foreign-value refusal.
- **Two-Layer Anti-Bootloop & Battery-Safe Health Guard**:
  - **Pre-OS Guard**: Tracks consecutive failed attempts on guarded persistent OS entries. Failure #1 automatically escalates to a verified `rollback` entry; failure #2 (or missing rollback) halts the loop — entering Fastboot/Recovery when USB/key is present, or executing a clean shutdown when unplugged or battery voltage `< 3600 mV` (structurally eliminating overnight bootloop battery drain).
  - **In-OS Runtime Guard**: Pairs a hardware/hypervisor watchdog, per-CPU liveness checks, and a configurable startup milestone window (default 180 s). Only after the OS proves healthy does it disarm the guard and restore normal restart reason.
- **Allocation-Free HiDPI Graphical Picker & Multi-Modal Input**: Pure-black linear GOP framebuffer layout, fixed-point integer rendering (`-mno-implicit-float` safe), hardware Volume/Power keys, USB HID keyboard, Pogo/I2C keyboard covers (with mandatory bus teardown and IRQ masking prior to OS handoff), and touchscreen input.
- **Unified Cross-OS Switcher Contract (`armbootctl`)**: Consistent CLI, structured JSON output, and exit-code contract across macOS (Startup Disk pane), Linux (CLI + systemd health-confirm unit), Android, Windows ARM64, and Maintenance OS.
- **Standalone EDK II Package & Cross-OS Startup Disk Companion**: de-branded, hardware-agnostic `OpenArmBootPkg` (boot picker state machine + thin UEFI application, zero libc) plus the Spec 06 Startup Disk companion contract and a zero-dependency reference TUI.
- **Board Support (BSP) Integration Kit (`boards/`)**: `template` minimal copy-ready template + `generic-uefi-esp` generic UEFI ESP backend + `qualcomm-sdam-v2` Qualcomm PMIC SDAM v2 backend references, with an integration guide and conformance-badge certification path.
- **macOS SwiftUI Startup Disk Companion (`apps/macos-startup-disk/`)**: native SwiftPM project implementing the Spec 06 contract via `armbootctl --json`: read-only probing, mandatory dry-run, and the read-back-verified double-write flow.
- **End-to-End Lifecycle Conformance Suite (`make e2e`)**: `tests/e2e/` simulates the full cross-OS lifecycle of atomic `ONE_SHOT` consumption, persistent `DEFAULT` switching, and anti-bootloop guard escalation.

---

## Architecture Overview

```mermaid
flowchart TD
    PWR["Power-On / Reset (SoC BootROM -> ABL / Platform Firmware)"] --> SEL["Pre-OS Selector<br/>(Check Recovery Mode / Vol Keys / Read Boot Control ABI)"]
    SEL -->|"Recovery / Off-Mode Charge / Fail-Safe"| STOCK["Stock OS (Android / OEM OS)<br/>Stock Partitions & _b Slot Untouched"]
    SEL -->|"Vol-Down or Guard Halt (USB Present)"| FB["Fastboot / Platform Recovery"]
    SEL -->|"UEFI Leg (Atomic ONE_SHOT Consume<br/>+ Write Decision Record)"| UEFI["UEFI Firmware + OpenArmBoot Picker<br/>(Parse armboot.toml + GOP UI)"]

    UEFI -->|"Guarded Persistent Entry"| GUARD["Anti-Bootloop Health Guard<br/>(count=0: Primary | count=1: Auto Rollback<br/>count>=2: Fastboot if USB / Shutdown if Unplugged)"]
    GUARD -->|"Primary / Rollback"| DARWIN["macOS / Darwin (XNU)"]
    UEFI -->|"Linux / GRUB / EFI Stub"| LINUX["Linux / Ubuntu"]
    UEFI -->|"Auto-Detect or Pinned bootmgfw.efi"| WIN["Windows ARM64"]
    UEFI -->|"Tools Submenu"| MAINT["Maintenance OS / UEFI Shell"]
    UEFI -->|"Android Action (Write ONE_SHOT + Cold Reset)"| SEL

    DARWIN -->|"Milestone Healthy (180s) -> Disarm<br/>armbootctl / Startup Disk"| CTRL[("Boot Control & Guard Store<br/>PMIC SDAM / UEFI NVRAM / pstore / ESP")]
    LINUX -->|"systemd health-confirm<br/>armbootctl"| CTRL
    STOCK -->|"nvmem / armbootctl"| CTRL
    CTRL -.->|"Read on Next Boot"| SEL
    CTRL -.->|"Pre-OS Read & Escalate"| GUARD
```

---

## Supported OS Matrix

| Operating System | Entry `type` | Launch Mechanism | Cross-OS Switcher | Health Guard Policy |
| --- | --- | --- | --- | --- |
| **Android / HyperOS (Stock)** | `android` / `action` | Pre-OS selector passthrough to stock kernel; zero writes to stock partitions | `armbootctl` / kernel `nvmem` (never raw SPMI) | Off (managed by stock AVB/BootControl) |
| **macOS / Darwin (XNU)** | `xnu` | UEFI loader -> kernel collection + ADT/FDT + TrustCache + Initrd | SwiftUI Startup Disk pane + gated sysctl | **Required**: 2-fail rollback/halt + 180 s watchdog milestone |
| **Linux / Ubuntu** | `linux` / `efi` | Linux EFI Stub or `EFI/ubuntu/grubaa64.efi` / `shimaa64.efi` | `armbootctl` CLI + `systemd` health-confirm unit | Optional (recommended for persistent installs; Vol-Up flip escape) |
| **Windows ARM64** | `windows` | Auto-scan or explicit volume binding for `\EFI\Microsoft\Boot\bootmgfw.efi` | Graphical picker tile + PowerShell module | Off by default (preserves native WinRE semantics) |
| **Maintenance OS** | `linux` (`role="maintenance"`) | Self-contained RAM Linux launched from `Tools` submenu | Offline verified backup/restore & GPT audit | Off (volatile RAM recovery image) |

---

## Specification Suite (v1.0)

Written in RFC 2119 style (`MUST` / `SHOULD` / `MAY`), Chinese-primary with bilingual technical headings and canonical English identifiers:

1. **[01 · Architecture & Declarative Manifest](spec/v1.0/01-architecture-and-manifest.md)** — ESP directory contract, zero-invasive partition invariants, `armboot.toml` specification, and JSON Schema ([`schema/armboot.v1.schema.json`](schema/armboot.v1.schema.json)).
2. **[02 · Boot Control ABI & Anti-Bootloop Health Guard](spec/v1.0/02-boot-control-and-health-guard.md)** — Atomic `ONE_SHOT` consumption, persistent `DEFAULT`, bit-exact PMIC SDAM v2 wire profile, generic 64-byte control block, and formal pre-OS + in-OS anti-bootloop state machine.
3. **[03 · Graphical Picker UI & Multi-Modal Input](spec/v1.0/03-picker-ui-and-input.md)** — GOP framebuffer layout, allocation-free integer HiDPI rendering, hardware/USB/Pogo/touch input mapping, mandatory teardown before handoff, and silent fast-boot.
4. **[04 · Cross-OS Switcher API (`armbootctl`)](spec/v1.0/04-cross-os-switcher-api.md)** — Standard CLI subcommands, structured JSON output, exit codes, and OS integration contracts (macOS, Linux, Android, Windows ARM64, Maintenance OS).
5. **[05 · Security Model & Conformance Certification](spec/v1.0/05-security-and-conformance.md)** — SHA-256 payload integrity, optional Ed25519/AVB signing, stock partition invariants, and Conformance Levels 1 / 2 / 3.
6. **[06 · Cross-OS Startup Disk Companion](spec/v1.0/06-startup-disk-api.md)** — Unified privilege-separation model, `armbootctl --json` IPC contract, mandatory dry-run + read-back verification double-write flow, and macOS / Linux / Windows integration guidelines.

---

## Reference C11 Core Library, Tooling & Conformance Suite

Ships both a **zero-libc freestanding C11 core library + native `armbootctl` CLI** and zero-dependency Python 3.11+ tooling with cross-language bit-exact parity tests:

```bash
# 1. Full conformance run: freestanding C11 check + ASan/UBSan C tests (incl. graphical picker state-machine tests) + 50 Python/C parity tests
make test

# 2. Exercise native C11 armbootctl (sdam-v2 & 64B OABCv1 esp-file backends)
./build/armbootctl --backend sdam-v2 --mock-byte 0xE3 --mock-guard 0x51 --json status
./build/armbootctl --backend esp-file --state-file /tmp/control.bin --json next ubuntu

# 3. Validate manifests against JSON Schema + semantic invariants
python3 tools/armboot_validate.py examples/armboot-arm64-tablet.toml
python3 tools/armboot_validate.py examples/armboot-minimal.toml --json

# 4. Exercise Spec 02 Boot Control & Anti-Bootloop simulator
python3 tools/bootctl_sim.py flag-apply --old 0x00 --req once-ubuntu
python3 tools/bootctl_sim.py guard-sim --sequence fail,fail,fail --has-rollback --usb
python3 tools/bootctl_sim.py guard-sim --sequence fail,fail,fail --has-rollback --battery-mv 3450 --usb

# 5. Run the Spec 06 Startup Disk companion reference TUI (interactive; for automation, use --non-interactive to script commands from stdin)
python3 tools/startup_disk_tui.py --armbootctl ./build/armbootctl --backend esp-file --state-file /tmp/control.bin
printf 'status\nnext ubuntu\n' | python3 tools/startup_disk_tui.py --armbootctl ./build/armbootctl --backend esp-file --state-file /tmp/control.bin --non-interactive

# 6. End-to-end lifecycle conformance suite (ONE_SHOT / DEFAULT / guard-escalation lifecycle simulation)
make e2e

# 7. Package the release and verify tarball integrity (staging + tar.gz + SHA256SUMS + --check)
scripts/package-release.sh
scripts/package-release.sh --check
```

- Freestanding C11 Core Headers: [`include/openarmboot/bootflag.h`](include/openarmboot/bootflag.h) · [`bootguard.h`](include/openarmboot/bootguard.h) · [`oabc_v1.h`](include/openarmboot/oabc_v1.h) · [`manifest.h`](include/openarmboot/manifest.h)
- C11 Core Library & CLI: [`src/core/oab_core.c`](src/core/oab_core.c) · [`src/armbootctl/armbootctl.c`](src/armbootctl/armbootctl.c) · [`Makefile`](Makefile)
- Standalone EDK II Package: [`edk2/OpenArmBootPkg/README.md`](edk2/OpenArmBootPkg/README.md) (standalone EDK II package: `OpenArmBootPickerLib` hardware-agnostic boot picker state machine + `OpenArmBootApp` + integration guide)
- Python Validator & Simulator: [`tools/armboot_validate.py`](tools/armboot_validate.py) · [`tools/bootctl_sim.py`](tools/bootctl_sim.py)
- Startup Disk Companion Reference TUI: [`tools/startup_disk_tui.py`](tools/startup_disk_tui.py) (zero-dependency Spec 06 reference implementation with `--non-interactive` scripted mode)
- Automated Conformance Tests: [`tests/c/test_core_c11.c`](tests/c/test_core_c11.c) · [`tests/c/test_picker_c11.c`](tests/c/test_picker_c11.c) · [`tests/test_conformance_v1.py`](tests/test_conformance_v1.py) · [`tests/test_c_parity.py`](tests/test_c_parity.py) · [`tests/test_startup_disk_tui.py`](tests/test_startup_disk_tui.py)
- Reference Manifests: [`examples/armboot-arm64-tablet.toml`](examples/armboot-arm64-tablet.toml) · [`examples/armboot-minimal.toml`](examples/armboot-minimal.toml)

---

## Board Support (BSP) Kit & Companion Deliverables (new in `v1.0.0-rc1`)

- **Board BSP reference kit `boards/`**: [`boards/template/README.md`](boards/template/README.md) (minimal template) · [`boards/generic-uefi-esp/README.md`](boards/generic-uefi-esp/README.md) (generic UEFI ESP backend) · [`boards/qualcomm-sdam-v2/README.md`](boards/qualcomm-sdam-v2/README.md) (SDAM v2 backend); start with [`docs/INTEGRATION-GUIDE.md`](docs/INTEGRATION-GUIDE.md), conformance certification and badges in [`docs/CONFORMANCE.md`](docs/CONFORMANCE.md).
- **macOS SwiftUI Startup Disk companion**: [`apps/macos-startup-disk/README.md`](apps/macos-startup-disk/README.md) (SwiftPM project, `armbootctl --json` client).
- **End-to-end lifecycle suite**: [`tests/e2e/test_e2e_lifecycle.py`](tests/e2e/test_e2e_lifecycle.py) (run via `make e2e`), simulation contract in [`docs/E2E-SIM.md`](docs/E2E-SIM.md).
- **Release packaging & pipeline**: `scripts/package-release.sh` (tarball + `SHA256SUMS` + `--check`) and [`.github/workflows/release.yml`](.github/workflows/release.yml) (release triggered on `v*` tags).

---

## Extraction & Release Roadmap

See **[`docs/EXTRACTION-PLAN.md`](docs/EXTRACTION-PLAN.md)** for the engineering plan detailing component extraction from our proven ARM64 reference implementation, SPDX license boundaries, and release milestones (`v0.1.0` -> `v1.0.0`). Phase 4 (`v1.0.0-rc1`) deliverables landed today: the board BSP reference kit (`boards/`), the macOS SwiftUI Startup Disk companion (`apps/macos-startup-disk/`), the end-to-end lifecycle conformance suite (`make e2e`), the release packaging script (`scripts/package-release.sh`), and the `v*` tag release pipeline — `v1.0.0-rc1` is now GA-candidate ready. Remaining `v1.0.0` GA items: QEMU `virt` / real-firmware end-to-end boot validation, more board BSPs, full Level 3 on-device certification (at least 2 hardware platforms), wire-protocol/schema/JSON-contract freeze, and signed SHA-256 + SBOM artifact packages — all closed out before GA per the roadmap.

---

## License

- Code, tools, schemas, and reference implementations: [**BSD-2-Clause-Patent**](LICENSE) (directly compatible with EDK II / Project Mu / UEFI firmware trees).
- Specifications and documentation (`spec/`, `docs/`): **CC-BY-4.0** (see [`LICENSE`](LICENSE)).
