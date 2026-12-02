# Changelog

All notable changes to OpenMultiBoot are documented here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and the project
adheres to [Semantic Versioning](https://semver.org/). The Chinese-primary
counterpart is [`CHANGELOG.md`](CHANGELOG.md).

> Note: test suite sizes keep growing with each delivery, so new-version
> entries name suites instead of totals; historical entries keep the counts
> measured at their release time.

## [1.0.0-rc1] - 2026-12-02

Phase 4 · Release Packaging & `v1.0.0` GA readiness, built on top of the
`v0.6.0` baseline (commit `2235d86`).

### Added
- **Board support (BSP) reference kit `boards/`**: `boards/template/` minimal copy-ready template, `boards/generic-uefi-esp/` generic UEFI ESP backend reference, `boards/qualcomm-sdam-v2/` Qualcomm PMIC SDAM v2 backend reference; with the integration guide [`docs/INTEGRATION-GUIDE.md`](docs/INTEGRATION-GUIDE.md) and the conformance badge certification path [`docs/CONFORMANCE.md`](docs/CONFORMANCE.md).
- **macOS SwiftUI Startup Disk companion `apps/macos-startup-disk/`**: native SwiftPM project implementing the [Spec 06](spec/v1.0/06-startup-disk-api.md) contract via the `multibootctl --json` IPC: read-only ESP probing, mandatory dry-run, and the read-back-verified double-write flow, with zero built-in privilege escalation.
- **End-to-end lifecycle conformance suite `tests/e2e/test_e2e_lifecycle.py`** and the `make e2e` target: simulates the full lifecycle of atomic `ONE_SHOT` consumption, persistent `DEFAULT` switching, anti-bootloop guard escalation, and rollback (simulation contract in [`docs/E2E-SIM.md`](docs/E2E-SIM.md)).
- **Release packaging script `scripts/package-release.sh`**: after `make clean && make lib cli`, stages `dist/openmultiboot-<version>/` (`bin/multibootctl`, `lib/libopenmultiboot.a`, public headers, `spec/`, `schema/`, `tools/`, `examples/`, `boards/`, `docs/`, `apps/macos-startup-disk/` sources, and the top-level governance files), produces `dist/openmultiboot-<version>-<os>-<arch>.tar.gz` plus `SHA256SUMS`; `--check` mode unpacks and verifies key artifacts, the recorded SHA-256, and `VERSION` consistency.
- **GitHub Actions release pipeline `.github/workflows/release.yml`**: triggered by `v*` tags; tests then packages on both ubuntu/macos, uploads tarball + `SHA256SUMS` artifacts, aggregates them into a GitHub Release, and attaches `CONFORMANCE-REPORT.txt` (captured `make test` + manifest validation output).
- **Release governance files**: `VERSION` (`1.0.0-rc1`), `CHANGELOG.md` / `CHANGELOG.en.md`, `CONTRIBUTING.md`, `SECURITY.md`, `CODE_OF_CONDUCT.md`.

### Changed
- `README.md` / `README.en.md` updated to `v1.0.0-rc1` status: new entries for the board BSP kit, the macOS SwiftUI companion, and the end-to-end lifecycle suite; quick-start now includes `make e2e` and `scripts/package-release.sh --check`.
- `docs/EXTRACTION-PLAN.md` roadmap: Phase 4 (`v1.0.0-rc1`) deliverables marked complete; GA leftovers narrowed to QEMU/real-firmware end-to-end validation, more board BSPs, and signing/SBOM.
- `.gitignore` extended with `apps/macos-startup-disk/.build/` and `apps/macos-startup-disk/*.xcodeproj`.

### Verified
- **Release packaging**: `scripts/package-release.sh` and `--check` verified on macOS (arm64) — the tarball layout, the recorded SHA-256, and per-file unpacked checks (executable CLI, static library, public headers, Spec 06, JSON Schema, `VERSION`) all pass.
- **Test suites** (counts keep growing; suites are named instead of totals): `make test` (freestanding C11 zero-libc check, ASan/UBSan C core and picker state-machine suites, Python conformance / bit-exact parity / startup-disk TUI suites), `make e2e` (end-to-end lifecycle suite), `tools/multiboot_validate.py` schema + semantic validation of every manifest under `examples/`, and the CI privacy & Markdown link audit.

## [0.6.0] - 2026-12-02

Phase 3 · Standalone EDK II package & cross-OS startup disk companion (commit `2235d86`).

### Added
- Standalone, de-branded EDK II package [`edk2/OpenMultiBootPkg/`](edk2/OpenMultiBootPkg/README.md): `OpenMultiBootCoreLib` (wrapping the freestanding C11 core), hardware-agnostic `OpenMultiBootPickerLib` boot picker state machine (decoupled via `OMB_UI_OPS`/`OMB_BACKEND_OPS` vtables), `OpenMultiBootApp` thin UEFI entry point, and integration README; zero libc, `-mgeneral-regs-only`.
- [Spec 06 · Cross-OS Startup Disk Companion](spec/v1.0/06-startup-disk-api.md) (privilege separation, `multibootctl --json` IPC contract, mandatory dry-run + read-back verification, exit-code UI behavior contract) and the zero-dependency reference TUI [`tools/startup_disk_tui.py`](tools/startup_disk_tui.py) (with `--non-interactive` scripted mode).
- `tests/c/test_picker_c11.c` host conformance suite for the picker state machine (ASan/UBSan, mock vtables, no EDK II source tree needed) and `tests/test_startup_disk_tui.py` TUI conformance tests.

### Changed
- `make test` now includes `test-picker`; `test-freestanding` additionally proves the picker library is zero-libc; CI adds an explicit "Picker state-machine host tests (ASan/UBSan)" step.

### Verified
- Python unittest suite 50/50 green (35 pre-existing + 15 new TUI conformance tests); the pre-existing C core suite plus 20 picker state-machine test functions pass 20/20, all under ASan/UBSan.
- Anti-bootloop safety invariants pinned: the guard commit (`0x00→0x51→0x56→0x58`) strictly precedes `LoadImage/StartImage`, low-battery (`< 3600 mV`) shutdown override, and strict zero-write refusal of corrupt/foreign control cells.

## [0.3.0] - 2026-12-02

Phase 2 · Freestanding C11 core library, native CLI & CI (commit `a47eff6`).

### Added
- Zero-libc freestanding C11 public header library [`include/openmultiboot/`](include/openmultiboot/bootflag.h) (`bootflag.h`, `bootguard.h` with the 48-byte Decision Record, `ombc_v1.h` 64-byte `OMBCv1` control block, `manifest.h`).
- Freestanding C11 reference library `libopenmultiboot.a` ([`src/core/omb_core.c`](src/core/omb_core.c)), native C11 `multibootctl` CLI ([`src/multibootctl/multibootctl.c`](src/multibootctl/multibootctl.c), `sdam-v2` / `esp-file` backends + read-back verification + Spec 04 JSON output), and the [`Makefile`](Makefile).
- Cross-language bit-exact parity tests: `tests/c/test_core_c11.c` (ASan/UBSan) + `tests/test_c_parity.py` (256×10 exhaustive comparison); GitHub Actions CI [`.github/workflows/ci.yml`](.github/workflows/ci.yml).

### Changed
- `tools/multiboot_validate.py` and the simulator aligned with the bit-exact encodings of the C11 implementation.

### Verified
- Python/C bit-exact parity 35/35 green; freestanding compilation plus `nm -u` zero-libc symbol check passes; CI runs on the ubuntu/macos matrix.

## [0.1.0] - 2026-12-02

Phase 1 · Standard foundation (commit `7b76481`).

### Added
- The complete five-part RFC-2119 industry specification suite `spec/v1.0/01..05` (architecture & manifest, boot control ABI & health guard, graphical picker & input, switcher API, security & conformance certification).
- Machine-verifiable [`schema/multiboot.v1.schema.json`](schema/multiboot.v1.schema.json) (JSON Schema Draft 2020-12) and the reference multi-OS manifests under [`examples/`](examples/multiboot-minimal.toml).
- Zero-dependency Python reference validator [`tools/multiboot_validate.py`](tools/multiboot_validate.py) and the Spec 02 full state-machine simulator [`tools/bootctl_sim.py`](tools/bootctl_sim.py).
- Automated conformance test suite [`tests/test_conformance_v1.py`](tests/test_conformance_v1.py).

### Verified
- Conformance tests 28/28 green (100% PASS).
