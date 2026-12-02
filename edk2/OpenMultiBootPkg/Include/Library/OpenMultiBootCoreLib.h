/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * OpenMultiBootCoreLib — Forwarding header exposing the freestanding core.
 *
 * Design note (single source of truth): the authoritative codec definitions
 * live at the repository root under `include/openmultiboot/`. This header
 * forwards to them via a fixed relative path (four levels up from
 * `Include/Library/` reaches the repo root), so EDK II consumers get the
 * exact same declarations as the host `Makefile` / CI build without any
 * `-I` include-path plumbing in the workspace. The companion
 * Library/OpenMultiBootCoreLib .c file includes `src/core/omb_core.c` the
 * same way, keeping implementation and headers in lockstep.
 */
#ifndef OPENMULTIBOOT_CORE_LIB_H
#define OPENMULTIBOOT_CORE_LIB_H

#include "../../../../include/openmultiboot/bootflag.h"
#include "../../../../include/openmultiboot/bootguard.h"
#include "../../../../include/openmultiboot/manifest.h"
#include "../../../../include/openmultiboot/ombc_v1.h"

#endif /* OPENMULTIBOOT_CORE_LIB_H */
