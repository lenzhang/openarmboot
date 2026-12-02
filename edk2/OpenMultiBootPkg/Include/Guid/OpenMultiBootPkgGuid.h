/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * OpenMultiBootPkg GUIDs.
 *
 * OPENMULTIBOOT_CTL_VARIABLE_GUID names the 64-byte OMBCv1 control block
 * stored as the `OpenMultiBootCtl` UEFI variable via gRT->GetVariable /
 * gRT->SetVariable. Variable attributes MUST be:
 *
 *   EFI_VARIABLE_NON_VOLATILE |
 *   EFI_VARIABLE_BOOTSERVICE_ACCESS |
 *   EFI_VARIABLE_RUNTIME_ACCESS
 *
 * The payload is the Spec 02 Profile B wire format: `OMBCv1_SIZE` (64) bytes
 * with a trailing IEEE CRC-32. An absent (or all-zero) variable decodes as a
 * clean baseline control block; a non-zero block with bad magic/version/CRC
 * is refused by the picker and never written back.
 */
#ifndef OPENMULTIBOOT_PKG_GUID_H
#define OPENMULTIBOOT_PKG_GUID_H

#include <Uefi/UefiBaseType.h>

#define OPENMULTIBOOT_CTL_VARIABLE_GUID                                                 \
  { 0x9C8B7A65, 0x4D3E, 0x4F21, { 0xA0, 0xB1, 0xC2, 0xD3, 0xE4, 0xF5, 0xA6, 0xB7 } } \

#endif /* OPENMULTIBOOT_PKG_GUID_H */
