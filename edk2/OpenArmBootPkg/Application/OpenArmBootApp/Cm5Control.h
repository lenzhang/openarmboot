/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#ifndef OAB_CM5_CONTROL_H
#define OAB_CM5_CONTROL_H

#include <Uefi.h>
#include <Protocol/SimpleFileSystem.h>
#include <Library/OpenArmBootPickerLib.h>

struct oab_cm5_storage {
    EFI_FILE_PROTOCOL *root;
    CHAR16 *path;
};

EFI_STATUS OabCm5OpenBootVolume(EFI_HANDLE ImageHandle, EFI_FILE_PROTOCOL **Root);
int OabCm5ReadControl(void *Ctx, uint8_t Raw[OABC_V1_SIZE]);
int OabCm5WriteControl(void *Ctx, const uint8_t Raw[OABC_V1_SIZE]);

#endif
