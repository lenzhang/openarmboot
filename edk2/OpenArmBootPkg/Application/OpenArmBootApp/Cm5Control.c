/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#ifdef OAB_TARGET_CM5

#include "Cm5Control.h"

#include <Library/BaseMemoryLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/LoadedImage.h>

EFI_STATUS
OabCm5OpenBootVolume(EFI_HANDLE ImageHandle, EFI_FILE_PROTOCOL **Root)
{
    EFI_LOADED_IMAGE_PROTOCOL *loaded;
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *fs;
    EFI_STATUS status;

    status = gBS->HandleProtocol(ImageHandle, &gEfiLoadedImageProtocolGuid,
                                 (void **)&loaded);
    if (EFI_ERROR(status)) {
        return status;
    }
    status = gBS->HandleProtocol(loaded->DeviceHandle,
                                 &gEfiSimpleFileSystemProtocolGuid, (void **)&fs);
    if (EFI_ERROR(status)) {
        return status;
    }
    return fs->OpenVolume(fs, Root);
}

int
OabCm5ReadControl(void *Ctx, uint8_t Raw[OABC_V1_SIZE])
{
    const struct oab_cm5_storage *storage = Ctx;
    EFI_FILE_PROTOCOL *file;
    UINT8 data[OABC_V1_SIZE + 1u];
    UINTN size = sizeof(data);
    EFI_STATUS status;

    status = storage->root->Open(storage->root, &file, storage->path,
                                 EFI_FILE_MODE_READ, 0);
    if (status == EFI_NOT_FOUND) {
        ZeroMem(Raw, OABC_V1_SIZE);
        return 0;
    }
    if (EFI_ERROR(status)) {
        return -1;
    }
    status = file->Read(file, &size, data);
    file->Close(file);
    if (EFI_ERROR(status) || (size != OABC_V1_SIZE)) {
        return -1;
    }
    CopyMem(Raw, data, size);
    return 0;
}

int
OabCm5WriteControl(void *Ctx, const uint8_t Raw[OABC_V1_SIZE])
{
    const struct oab_cm5_storage *storage = Ctx;
    EFI_FILE_PROTOCOL *file;
    UINT8 data[OABC_V1_SIZE + 1u];
    UINTN size = sizeof(data);
    EFI_STATUS status;

    status = storage->root->Open(storage->root, &file, storage->path,
                                 EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE |
                                 EFI_FILE_MODE_CREATE, 0);
    if (EFI_ERROR(status)) {
        return -1;
    }
    /* A new file is empty. Avoid overwriting longer or truncated records. */
    status = file->Read(file, &size, data);
    if (!EFI_ERROR(status) && (size != 0u) && (size != OABC_V1_SIZE)) {
        status = EFI_VOLUME_CORRUPTED;
    }
    if (!EFI_ERROR(status)) {
        status = file->SetPosition(file, 0);
    }
    if (!EFI_ERROR(status)) {
        size = OABC_V1_SIZE;
        CopyMem(data, Raw, size);
        status = file->Write(file, &size, data);
        if (!EFI_ERROR(status) && (size != OABC_V1_SIZE)) {
            status = EFI_DEVICE_ERROR;
        }
    }
    if (!EFI_ERROR(status)) {
        status = file->Flush(file);
    }
    file->Close(file);
    if (EFI_ERROR(status) || OabCm5ReadControl(Ctx, data) != 0) {
        return -1;
    }
    return CompareMem(data, Raw, OABC_V1_SIZE) == 0 ? 0 : -1;
}

#endif
