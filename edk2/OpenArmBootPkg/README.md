<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->

# OpenArmBootPkg — Standalone EDK II Boot Picker Package

`OpenArmBootPkg` is the Phase 3 (v0.6.0) EDK II / Project Mu package of
OpenArmBoot: a de-branded, hardware-agnostic UEFI boot picker implementing
Specs [01](../../spec/v1.0/01-architecture-and-manifest.md),
[02](../../spec/v1.0/02-boot-control-and-health-guard.md) and
[03](../../spec/v1.0/03-picker-ui-and-input.md). Everything in this package
is `BSD-2-Clause-Patent`, compatible with EDK II and Project Mu licensing.

The picker state machine is **pure freestanding C11**: zero libc calls, zero
heap allocation, zero floating-point/SIMD. No board file, no vendor name and
no absolute build path is baked into any module — generic ARM64 and x86_64
UEFI platforms integrate by supplying two small vtables.

## Architecture

```text
+---------------------------------------------------------------+
|                    OpenArmBootApp (UEFI_APPLICATION)        |
|   ConOut renderer (OAB_UI_OPS)   NVRAM OABCv1 (OAB_BACKEND)   |
+----------------------------------+----------------------------+
                                   |  vtables only
+----------------------------------+----------------------------+
|        OpenArmBootPickerLib (BASE, freestanding C11)        |
|   focus priority · countdown · one-shot consume · guard arm   |
|   0x00 -> 0x51 -> 0x56 -> 0x58 escalation (Spec 02)           |
+----------------------------------+----------------------------+
                                   | includes (relative, repo root)
+----------------------------------+----------------------------+
|        OpenArmBootCoreLib (BASE) == src/core/oab_core.c     |
|   bootflag · bootguard · OABCv1 64B block + CRC-32 · manifest |
+---------------------------------------------------------------+
```

Library sources are thin wrappers that include the repository-root sources
directly (`src/core/oab_core.c`, `include/openarmboot/*.h`), so the
firmware and the host `make test` suite exercise byte-identical code and no
`-I` include-path plumbing is required in the workspace.

## Integration points (the ONLY platform-supplied hooks)

1. **`OAB_UI_OPS`** (`Include/Library/OpenArmBootPickerLib.h`) — frame
   rendering (`draw_frame`) and status text (`banner`). Any renderer works:
   ConOut text, GOP graphics, touch UI, or nothing at all (NULL).
2. **`OAB_BACKEND_OPS`** — control/guard storage (`control_read` /
   `control_write_verified` for the 64-byte OABCv1 cell, `guard_read` /
   `guard_write_verified` for PMIC SDAM v2), power inputs (`battery_mv`,
   `usb_present`, `power_off`, `reboot`, `enter_fastboot`) and `launch`
   (LoadImage/StartImage or a pre-OS jump). Every write path MUST be atomic
   with read-back verification.

The picker session itself is statically allocated, never moved, and driven
by `oab_picker_feed()` (logical input events) plus `oab_picker_poll(now_ms)`
from the platform's main loop.

## Integrating on a generic EDK II platform

Works on any generic UEFI ARM64/x86_64 firmware: a Qualcomm-class ARM64
tablet (SM8xxx-series, PMIC SDAM cells), Apple Silicon, Raspberry Pi,
QEMU `virt`, or a standard x86_64 PC.

1. **Add the package to the workspace.** Place `OpenArmBootPkg` inside a
   directory listed in `PACKAGES_PATH` (or clone this repo and point
   `PACKAGES_PATH` at its `edk2/` directory).
2. **Build the app:**
   `build -a AARCH64 -t GCC -p OpenArmBootPkg/OpenArmBootPkg.dsc`
   (or `-a X64`). The DSC wires the MdePkg library instances and the two
   package libraries.
3. **Supply a real manifest.** `OpenArmBootApp.c` embeds a static
   *reference* manifest only; real platforms parse their own
   `armboot.toml` (Spec 01) into `struct oab_manifest`.
4. **Supply the backend:**
   - NVRAM / pstore / ESP-file platforms: provide `control_read` and
     `control_write_verified` for the 64-byte `OpenArmBootCtl` variable
     (GUID from `Include/Guid/OpenArmBootPkgGuid.h`; attributes
     NON_VOLATILE | BOOTSERVICE_ACCESS | RUNTIME_ACCESS). A missing variable
     must read as an all-zero baseline, not an error.
   - SDAM platforms (e.g. Qualcomm-class ARM64 tablets with PMIC SDAM):
     provide `guard_read` / `guard_write_verified` for the flag byte (0x49)
     and guard byte (0x4A), plus an `oab_sdam_mapping` translating the
     decoded once/default fields to manifest entry ids.
5. **Host unit tests.** The picker is host-testable without hardware: see
   `tests/c/` for the C conformance suite (`test_core_c11.c`; a
   `test_picker_c11.c` conformance test targets the picker state machine),
   driven by `make test` in the [repository Makefile](../../Makefile).

## Strict policy invariants (enforced by the library, tested on host)

- An unguarded OS (e.g. Windows) is **never** a persistent default —
  `oab_picker_set_default` refuses it with `OAB_PICK_ERR_POLICY`; it is a
  strict one-shot only.
- The anti-bootloop guard byte is committed **before**
  `LoadImage`/`StartImage`; a commit failure aborts dispatch — a guarded
  entry never launches without a committed guard.
- Foreign or corrupt control cells are **never written back**: the picker
  banners, refuses, and keeps a clean baseline in memory.
- A pending one-shot is consumed (cleared, verified) **before** any launch;
  stale ids never persist, even when the target entry is missing.
- The first mapped key permanently cancels the countdown (Spec 03 §4);
  countdown expiry performs exactly one dispatch, and terminal results are
  sticky across polls.
- Silent fast-boot (`timeout == 0`) dispatches the auto target on the first
  poll with zero UI delay.
- Guard escalation is 0x00 → 0x51 → 0x56 (rollback) → 0x58 (halt:
  fastboot when USB is attached, shutdown otherwise); a foreign guard byte
  is bypassed, never written.

## Licensing

`BSD-2-Clause-Patent` on every file (SPDX headers), matching EDK II /
Project Mu practice. The package carries no vendor identifiers and no
private paths; the privacy audit in [CI](../../.github/workflows/ci.yml)
enforces this repo-wide.
