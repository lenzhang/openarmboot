/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * OpenArmBootCoreLib wrapper translation unit.
 *
 * Single source of truth: rather than duplicating the codec implementations
 * for the EDK II world, this TU includes the repository-root freestanding
 * core verbatim (`src/core/oab_core.c` via a fixed relative path). The core
 * is pure C11 with zero libc calls, zero heap allocation and zero FP/SIMD,
 * so it compiles unmodified inside an EDK II build and the host `make test`
 * suite keeps exercising exactly the same code the firmware links against.
 * This also avoids any -I include-path plumbing in EDK II workspaces: the
 * core headers arrive through the same relative path from
 * Include/Library/OpenArmBootCoreLib.h.
 */
#include "../../../../src/core/oab_core.c"
