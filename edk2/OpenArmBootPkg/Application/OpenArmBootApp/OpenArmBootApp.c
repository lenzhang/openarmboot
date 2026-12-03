/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * OpenArmBootApp — reference UEFI application hosting the portable
 * OpenArmBoot picker (OpenArmBootPkg, Spec 01/02/03).
 *
 * Wires the freestanding OAB picker state machine to:
 *   - the shared graphical renderer on GOP with a ConOut fallback,
 *   - UEFI runtime variables or a file on the CM5 boot volume for OABCv1,
 *   - ResetSystem + LoadImage/StartImage as the power/launch backend.
 *
 * The generic build uses a reference manifest. The CM5 build uses its
 * compiled board profile.
 *
 * The picker itself is the freestanding, zero-libc core; this application
 * lives inside the UEFI world and may use EDK II libraries (BaseMemoryLib
 * CompareMem is the read-back verifier for the control variable).
 */

#include <Uefi.h>
#include <Library/UefiApplicationEntryPoint.h>
#include <Library/UefiLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Library/DevicePathLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PrintLib.h>
#include <Protocol/SimpleFileSystem.h>
#include <Protocol/DevicePath.h>
#include <Protocol/GraphicsOutput.h>
#include <Protocol/LoadedImage.h>
#include <Protocol/SimpleTextIn.h>
#include <Protocol/SimpleTextOut.h>
#include <Guid/OpenArmBootPkgGuid.h>
#include <Library/OpenArmBootCoreLib.h>
#include <Library/OpenArmBootPickerLib.h>
#include <Library/OpenArmBootGraphics.h>

#ifdef OAB_TARGET_CM5
#include "../../../../boards/raspberrypi-cm5/oab_cm5_profile.h"
#include "Cm5Control.h"
#else
/*
 * Reference manifest: real platforms supply their own parsed armboot.toml.
 * macOS (XNU) and Ubuntu (EFI) are persistent guarded primaries. Ubuntu's
 * rollback entry is also the guard's escalation target. Android is an action.
 */
static const struct oab_entry m_ref_entries[] = {
    { "macos",   "macOS",           OAB_ENTRY_XNU,    OAB_ROLE_PRIMARY,
      true, "EFI\\boot\\xnu.efi",   0, 0, 0, 0, OAB_ACTION_NONE,
      true, OAB_GUARD_AUTO, 0 },
    { "ubuntu",  "Ubuntu",          OAB_ENTRY_EFI,    OAB_ROLE_PRIMARY,
      true, "EFI\\ubuntu\\grub.efi", 0, 0, 0, 0, OAB_ACTION_NONE,
      true, OAB_GUARD_AUTO, "ubuntu-rb" },
    { "ubuntu-rb", "Ubuntu rollback", OAB_ENTRY_EFI,  OAB_ROLE_ROLLBACK,
      true, "EFI\\ubuntu\\rb.efi",  0, 0, 0, 0, OAB_ACTION_NONE,
      true, OAB_GUARD_AUTO, 0 },
    { "android", "Android",         OAB_ENTRY_ACTION, OAB_ROLE_PRIMARY,
      true, 0, 0, 0, 0, 0, OAB_ACTION_ANDROID,
      false, OAB_GUARD_NEVER, 0 },
};

static const struct oab_manifest m_ref_manifest = {
    OAB_MANIFEST_VERSION,
    { "macos", 5, OAB_PICKER_GRAPHICAL, false, 0u, 0u, 0u },
    { OAB_BACKEND_UEFI_NVRAM, 0u, 0u, 0u, 0 },            /* control config */
    m_ref_entries,
    sizeof(m_ref_entries) / sizeof(m_ref_entries[0]),
};
#endif

/* ---- OAB_UI_OPS: GOP renderer and ConOut fallback ---- */

static CHAR16 m_ui_buf[256];
static struct oab_graphics m_graphics;
static BOOLEAN m_graphical;
static uint8_t m_icon_pixels[4][OAB_BOOT_ICON_BYTES + 1u];
static struct oab_boot_icon m_icons[4];

static BOOLEAN open_gop(EFI_GRAPHICS_OUTPUT_PROTOCOL *gop)
{
    if (gop == NULL || gop->Mode == NULL || gop->Mode->Info == NULL ||
        gop->Mode->FrameBufferBase == 0) {
        return FALSE;
    }
    const EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *info = gop->Mode->Info;
    if (info->PixelFormat != PixelRedGreenBlueReserved8BitPerColor &&
        info->PixelFormat != PixelBlueGreenRedReserved8BitPerColor) {
        return FALSE;
    }
    if (info->PixelsPerScanLine > MAX_UINTN / 4u) {
        return FALSE;
    }
    const struct oab_framebuffer surface = {
        .pixels = (uint8_t *)(UINTN)gop->Mode->FrameBufferBase,
        .bytes = gop->Mode->FrameBufferSize,
        .stride = (size_t)info->PixelsPerScanLine * 4u,
        .width = info->HorizontalResolution,
        .height = info->VerticalResolution,
        .rgb = info->PixelFormat == PixelRedGreenBlueReserved8BitPerColor,
    };
    const unsigned options = OAB_GFX_OPTION(OAB_GFX_RESTART) | OAB_GFX_OPTION(OAB_GFX_SHUTDOWN) |
                             OAB_GFX_OPTION(OAB_GFX_TEXT) | OAB_GFX_OPTION(OAB_GFX_ADVANCED);
    return (BOOLEAN)oab_graphics_init(&m_graphics, &surface, options);
}

static void init_display(enum oab_picker_mode mode)
{
    m_graphical = FALSE;
    if (mode != OAB_PICKER_GRAPHICAL) return;

    EFI_GRAPHICS_OUTPUT_PROTOCOL *gop = NULL;
    if (gST->ConsoleOutHandle != NULL &&
        !EFI_ERROR(gBS->HandleProtocol(gST->ConsoleOutHandle, &gEfiGraphicsOutputProtocolGuid,
                                      (VOID **)&gop))) {
        m_graphical = open_gop(gop);
    }
    if (!m_graphical && !EFI_ERROR(gBS->LocateProtocol(&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&gop))) {
        m_graphical = open_gop(gop);
    }
    if (m_graphical) gST->ConOut->EnableCursor(gST->ConOut, FALSE);
}

static void load_boot_icons(EFI_HANDLE image, const struct oab_manifest *manifest)
{
    EFI_LOADED_IMAGE_PROTOCOL *loaded = NULL;
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *fs = NULL;
    EFI_FILE_PROTOCOL *root = NULL;
    if (EFI_ERROR(gBS->HandleProtocol(image, &gEfiLoadedImageProtocolGuid, (VOID **)&loaded)) ||
        EFI_ERROR(gBS->HandleProtocol(loaded->DeviceHandle, &gEfiSimpleFileSystemProtocolGuid, (VOID **)&fs)) ||
        EFI_ERROR(fs->OpenVolume(fs, &root))) return;

    size_t count = 0;
    for (size_t i = 0; i < manifest->entry_count && count < sizeof(m_icons) / sizeof(m_icons[0]); ++i) {
        const struct oab_entry *entry = &manifest->entries[i];
        if (!entry->enabled) continue;
        /* The reference app uses compile-time trusted entry IDs. */
        CHAR16 path[128];
        UnicodeSPrint(path, sizeof(path), L"\\EFI\\OpenArmBoot\\icons\\%a.rgba", entry->id);
        EFI_FILE_PROTOCOL *file = NULL;
        if (EFI_ERROR(root->Open(root, &file, path, EFI_FILE_MODE_READ, 0))) continue;
        UINTN length = sizeof(m_icon_pixels[count]);
        if (!EFI_ERROR(file->Read(file, &length, m_icon_pixels[count])) && length == OAB_BOOT_ICON_BYTES) {
            m_icons[count] = (struct oab_boot_icon){ entry->id, m_icon_pixels[count] };
            ++count;
        }
        file->Close(file);
    }
    root->Close(root);
    oab_graphics_set_icons(&m_graphics, m_icons, count);
}

static CHAR16 *ascii_to_text(const char *s)
{
    size_t i;
    if (s == 0) {
        m_ui_buf[0] = L'\0';
        return m_ui_buf;
    }
    for (i = 0u; (i < 250u) && (s[i] != '\0'); i++) {
        m_ui_buf[i] = (CHAR16)(unsigned char)s[i];
    }
    m_ui_buf[i] = L'\0';
    return m_ui_buf;
}

static void ui_draw_frame(void *ctx, const struct oab_picker_view *view)
{
    EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *con = gST->ConOut;
    size_t i;

    (void)ctx;
    if (m_graphical) {
        oab_graphics_draw(&m_graphics, view);
        return;
    }
    con->ClearScreen(con);
    con->SetAttribute(con, EFI_TEXT_ATTR(EFI_LIGHTGRAY, EFI_BLACK));
    Print(L"OpenArmBoot boot selector\n\n");

    for (i = 0u; (i < view->count) && (i < 12u); i++) {
        if (i == view->focus) {
            Print(L"  > %s\n", ascii_to_text(view->entries[i]->title));
        } else {
            Print(L"    %s\n", ascii_to_text(view->entries[i]->title));
        }
    }

    if (view->countdown_active) {
        int left = view->countdown_left_s;
        /* Spec 03 §4: clamp the visible countdown digit to 1..9. */
        if (left < 1) {
            left = 1;
        }
        if (left > 9) {
            left = 9;
        }
        Print(L"\n  [ %d ]\n", left);
    }
    if (view->banner != 0) {
        Print(L"\n  !! %s\n", ascii_to_text(view->banner));
    }
    Print(L"\nArrows/Volumes: move  Enter/Power: boot  Esc: full menu\n");
}

static void ui_banner(void *ctx, const char *msg)
{
    (void)ctx;
    if (!m_graphical) Print(L"OpenArmBoot: %s\n", ascii_to_text(msg));
}

static const struct oab_ui_ops m_ui_ops = {
    NULL,             /* ctx unused: renderer writes gST->ConOut directly */
    ui_draw_frame,
    ui_banner,
};

/* ---- OAB_BACKEND_OPS: UEFI NVRAM OABCv1 control cell + power/launch ---- */

#ifndef OAB_TARGET_CM5
static EFI_GUID m_ctl_guid = OPENARMBOOT_CTL_VARIABLE_GUID;
#define CTL_VAR_NAME  L"OpenArmBootCtl"
#define CTL_ATTRS     (EFI_VARIABLE_NON_VOLATILE | \
                       EFI_VARIABLE_BOOTSERVICE_ACCESS | \
                       EFI_VARIABLE_RUNTIME_ACCESS)

static int nvram_control_read(void *ctx, uint8_t raw[OABC_V1_SIZE])
{
    UINTN size = OABC_V1_SIZE;
    UINT32 attrs;
    EFI_STATUS status;
    (void)ctx;

    status = gRT->GetVariable(CTL_VAR_NAME, &m_ctl_guid, &attrs, &size, raw);
    if (status == EFI_NOT_FOUND) {
        /* Missing variable is a clean baseline, NOT an error: zero the cell
         * so oabc_v1_unpack decodes it as the canonical empty block. */
        ZeroMem(raw, OABC_V1_SIZE);
        return 0;
    }
    if (EFI_ERROR(status) || (size != OABC_V1_SIZE)) {
        return -1;
    }
    return 0;
}

static int nvram_control_write_verified(
    void *ctx, const uint8_t raw[OABC_V1_SIZE])
{
    UINTN size = OABC_V1_SIZE;
    UINT8 readback[OABC_V1_SIZE];
    UINT32 attrs;
    EFI_STATUS status;
    (void)ctx;

    CopyMem(readback, raw, OABC_V1_SIZE);
    status = gRT->SetVariable(CTL_VAR_NAME, &m_ctl_guid, CTL_ATTRS,
                              OABC_V1_SIZE, readback);
    if (EFI_ERROR(status)) {
        return -1;
    }
    /* Atomic read-back verification (CompareMem is BaseMemoryLib, allowed
     * here — only the picker library itself must be libc-free). */
    status = gRT->GetVariable(CTL_VAR_NAME, &m_ctl_guid, &attrs, &size, readback);
    if (EFI_ERROR(status) || (size != OABC_V1_SIZE)) {
        return -1;
    }
    return (CompareMem(readback, raw, OABC_V1_SIZE) == 0) ? 0 : -1;
}
#endif

static void be_power_off(void *ctx)
{
    (void)ctx;
    gRT->ResetSystem(EfiResetShutdown, EFI_SUCCESS, 0, NULL);
}

static void be_reboot(void *ctx)
{
    (void)ctx;
    gRT->ResetSystem(EfiResetCold, EFI_SUCCESS, 0, NULL);
}

static void be_enter_fastboot(void *ctx)
{
    /* Reference UEFI platforms have no fastboot mode: fall back to reboot. */
    be_reboot(ctx);
}

static CHAR16 m_launch_path[OAB_PATH_MAX_LEN + 4u];

static void path_to_text(const char *path, CHAR16 *text)
{
    size_t i;
    text[0] = L'\\';
    for (i = 0u; (i < OAB_PATH_MAX_LEN) && (path[i] != '\0'); i++) {
        text[i + 1u] = (path[i] == '/') ? L'\\' : (CHAR16)(unsigned char)path[i];
    }
    text[i + 1u] = L'\0';
}

static int be_launch(void *ctx, const struct oab_entry *entry)
{
    EFI_HANDLE *handles = 0;
    UINTN count = 0u;
    UINTN i;
    int launched = -1;
    EFI_STATUS status;
    (void)ctx;

    if ((entry == 0) || (entry->path == 0)) {
        return -1;
    }
    path_to_text(entry->path, m_launch_path);

    status = gBS->LocateHandleBuffer(ByProtocol,
                                     &gEfiSimpleFileSystemProtocolGuid,
                                     NULL, &count, &handles);
    if (EFI_ERROR(status)) {
        return -1;
    }

    for (i = 0u; i < count; i++) {
        EFI_DEVICE_PATH_PROTOCOL *path;
        EFI_HANDLE image = 0;

        path = FileDevicePath(handles[i], m_launch_path);
        if (path == NULL) {
            continue;
        }
        status = gBS->LoadImage(FALSE, gImageHandle, path, NULL, 0, &image);
        FreePool(path);
        if (EFI_ERROR(status)) {
            continue;
        }
        if (m_graphical) {
            gST->ConOut->ClearScreen(gST->ConOut);
            gST->ConOut->EnableCursor(gST->ConOut, TRUE);
        }
        status = gBS->StartImage(image, 0, 0);
        if (m_graphical) {
            gST->ConOut->EnableCursor(gST->ConOut, FALSE);
            m_graphics.painted = false;
        }
        /* Normally StartImage never returns; if it does, the boot failed. */
        launched = EFI_ERROR(status) ? -1 : 0;
        break;
    }

    if (handles != 0) {
        FreePool(handles);
    }
    return launched;
}

#ifdef OAB_TARGET_CM5
static struct oab_cm5_storage m_cm5_storage;
static CHAR16 m_control_path[OAB_PATH_MAX_LEN + 4u];
#endif

static const struct oab_backend_ops m_backend_ops = {
#ifdef OAB_TARGET_CM5
    &m_cm5_storage,
    OabCm5ReadControl,
    OabCm5WriteControl,
#else
    NULL,                        /* ctx */
    nvram_control_read,          /* control_read */
    nvram_control_write_verified,/* control_write_verified */
#endif
    0, 0,                        /* guard_read / guard_write_verified (OABC) */
    0, 0,                        /* battery_mv / usb_present: unknown (0/0) */
    be_power_off,
    be_reboot,
    be_enter_fastboot,
    be_launch,
    0,                           /* payload_available: trust the manifest */
};

/* ---- Main loop ---- */

static struct oab_picker_session m_session;

static int result_is_terminal(enum oab_picker_result r)
{
    switch (r) {
    case OAB_PR_LAUNCH_STARTED:
    case OAB_PR_REBOOT_REQUESTED:
    case OAB_PR_SHUTDOWN_REQUESTED:
    case OAB_PR_REBOOT_TO_FASTBOOT:
        return 1;
    default:
        /* RUNNING / IDLE_WAIT_INPUT / LAUNCH_FAILED keep the loop alive so
         * the user can pick a fallback after a failed boot. */
        return 0;
    }
}

EFI_STATUS
EFIAPI
OmbAppMain (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
    struct oab_picker_config cfg;
    enum oab_picker_status status;
    enum oab_picker_result result;
    uint32_t now_ms = 0u;
#ifdef OAB_TARGET_CM5
    EFI_STATUS fs_status;
#endif

    (void)SystemTable;

    ZeroMem(&cfg, sizeof(cfg));
#ifdef OAB_TARGET_CM5
    fs_status = OabCm5OpenBootVolume(ImageHandle, &m_cm5_storage.root);
    if (EFI_ERROR(fs_status)) {
        Print(L"OpenArmBoot could not open the application boot volume: %r\n", fs_status);
        return fs_status;
    }
    path_to_text(oab_cm5_manifest.control.esp_control_path, m_control_path);
    m_cm5_storage.path = m_control_path;
    cfg.manifest              = &oab_cm5_manifest;
#else
    (void)ImageHandle;
    cfg.manifest              = &m_ref_manifest;
#endif
    cfg.flavor                = OAB_CTRL_FLAVOR_OABC_V1;
    cfg.sdam                  = 0;
    cfg.countdown_sec         = -1;  /* use manifest boot.timeout_sec */
    cfg.low_batt_threshold_mv = 0u;  /* -> OAB_GUARD_LOW_BATT_MV default */
    cfg.silent_fast_boot      = 0;
    init_display(cfg.manifest->boot.picker_mode);
    if (m_graphical) load_boot_icons(ImageHandle, cfg.manifest);

    status = oab_picker_init(&m_session, &cfg, &m_backend_ops, &m_ui_ops);
    if (status != OAB_PICK_OK) {
        Print(L"OpenArmBoot init failed: %d\n", (int)status);
#ifdef OAB_TARGET_CM5
        m_cm5_storage.root->Close(m_cm5_storage.root);
#endif
        return EFI_UNSUPPORTED;
    }

    /* Map ConIn keystrokes to the six logical picker events (Spec 03 §5.1);
     * each 50 ms stall iteration advances the monotonic ms clock. */
    for (;;) {
        EFI_INPUT_KEY key;
        enum oab_picker_event event = OAB_EVT_NONE;

        if (gST->ConIn->ReadKeyStroke(gST->ConIn, &key) == EFI_SUCCESS) {
            switch (key.ScanCode) {
            case SCAN_LEFT:
            case SCAN_UP:
                event = OAB_EVT_PREV;
                break;
            case SCAN_RIGHT:
            case SCAN_DOWN:
                event = OAB_EVT_NEXT;
                break;
            case SCAN_ESC:
                event = OAB_EVT_BACK;
                break;
            default:
                break;
            }
            if (event == OAB_EVT_NONE) {
                if ((key.UnicodeChar == CHAR_CARRIAGE_RETURN) ||
                    (key.UnicodeChar == L' '))
                {
                    event = OAB_EVT_CONFIRM;
                } else if (key.UnicodeChar == CHAR_BACKSPACE) {
                    event = OAB_EVT_BACK;
                }
            }
        }

        if (m_graphical) {
            const enum oab_graphics_action action = oab_graphics_feed(&m_graphics, &m_session, event, now_ms);
            switch (action) {
            case OAB_GFX_TEXT:
                m_graphical = FALSE;
                gST->ConOut->EnableCursor(gST->ConOut, TRUE);
                ui_draw_frame(NULL, &m_session.view);
                break;
            case OAB_GFX_RESTART:
                be_reboot(NULL);
                break;
            case OAB_GFX_SHUTDOWN:
                be_power_off(NULL);
                break;
            default:
                break;
            }
        } else {
            oab_picker_feed(&m_session, event, now_ms);
        }
        result = oab_picker_poll(&m_session, now_ms);
        if (result_is_terminal(result)) {
            break; /* reset/shutdown dispatched, or the payload is running */
        }
        gBS->Stall(50000u);
        now_ms += 50u;
    }

#ifdef OAB_TARGET_CM5
    m_cm5_storage.root->Close(m_cm5_storage.root);
#endif
    return EFI_SUCCESS;
}
