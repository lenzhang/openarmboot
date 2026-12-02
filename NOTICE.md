# Notices

Copyright © 2026 the OpenArmBoot contributors. All rights reserved.

OpenArmBoot — an industry-standard, hardware-agnostic Multi-OS Boot
Specification & Reference Toolkit for ARM64 / UEFI / mobile-PC devices.
Canonical repository: <https://github.com/lenzhang/openarmboot>.

## Trademark Notice

**Arm® is a registered trademark of Arm Limited (or its subsidiaries or
affiliates) in the US and/or elsewhere. OpenArmBoot is an independent
open-source project and is not affiliated with, sponsored by, or endorsed by
Arm Limited.**

**商标声明**：Arm® 是 Arm Limited（或其子公司或关联公司）在美国和/或其他国家/地区的注册商标。OpenArmBoot 是一个独立的开源项目，与 Arm Limited 不存在任何隶属、赞助或背书关系。

All other product names, logos, brands, and trademarks cited in this
repository (including UniXNU, Android, macOS, Ubuntu, Windows, Qualcomm, and
any other marks) are the property of their respective owners. Such references
are for identification and interoperability purposes only and do not imply
affiliation, sponsorship, or endorsement.

## Licensing

- Code, tools, JSON schemas, and reference implementations: **BSD-2-Clause-Patent**
  (see [`LICENSE`](LICENSE)); compatible with EDK II / Project Mu / UEFI firmware trees.
- Specifications and documentation (`spec/`, `docs/`): **CC-BY-4.0** (see [`LICENSE`](LICENSE)).

SPDX license identifiers are declared per source file
(`SPDX-License-Identifier: BSD-2-Clause-Patent`).

## Legacy Manifest Compatibility

Bootloaders conforming to this project `SHOULD` keep recognizing legacy
manifest paths for zero-friction migration of existing ARM64 multi-OS
deployments (read-only recognition; see
[`spec/v1.0/01-architecture-and-manifest.md`](spec/v1.0/01-architecture-and-manifest.md) §3.3):

- `/EFI/OpenArmBoot/armboot.toml` — v1.0 standard path
- `/EFI/OpenMultiBoot/multiboot.toml` — legacy draft-era path (renamed project)
- `/EFI/UniXNU/unixnu.toml` — legacy UniXNU deployment path

The command-line tool is `armbootctl` (formerly `multibootctl` in the
unpublished draft era; no compatibility shim is shipped — use `armbootctl`).
