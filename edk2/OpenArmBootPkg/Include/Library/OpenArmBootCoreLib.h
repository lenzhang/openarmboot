/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * OpenArmBootCoreLib — Forwarding header exposing the freestanding core.
 *
 * Design note (single source of truth): the authoritative codec definitions
 * live at the repository root under `include/openarmboot/`. This header
 * forwards to them via a fixed relative path (four levels up from
 * `Include/Library/` reaches the repo root), so EDK II consumers get the
 * exact same declarations as the host `Makefile` / CI build without any
 * `-I` include-path plumbing in the workspace. The companion
 * Library/OpenArmBootCoreLib .c file includes `src/core/oab_core.c` the
 * same way, keeping implementation and headers in lockstep.
 */
#ifndef OPENARMBOOT_CORE_LIB_H
#define OPENARMBOOT_CORE_LIB_H

#include "../../../../include/openarmboot/bootflag.h"
#include "../../../../include/openarmboot/bootguard.h"
#include "../../../../include/openarmboot/manifest.h"
#include "../../../../include/openarmboot/oabc_v1.h"

#endif /* OPENARMBOOT_CORE_LIB_H */
