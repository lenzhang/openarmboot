/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * OpenMultiBootApp — reference UEFI application hosting the portable
 * OpenMultiBoot picker (OpenMultiBootPkg, Spec 01/02/03).
 *
 * Wires the freestanding OMB picker state machine to:
 *   - ConOut (EFI_SIMPLE_TEXT_OUTPUT) as the OMB_UI_OPS renderer,
 *   - UEFI runtime variables as the OMBCv1 OMB_BACKEND_OPS control cell,
 *   - ResetSystem + LoadImage/StartImage as the power/launch backend.
 *
 * The manifest below is a STATIC REFERENCE ONLY: real platforms supply their
 * own parsed `multiboot.toml` (Spec 01) with their own entries.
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
#include <Protocol/SimpleFileSystem.h>
#include <Protocol/DevicePath.h>
#include <Protocol/SimpleTextIn.h>
#include <Protocol/SimpleTextOut.h>
#include <Guid/OpenMultiBootPkgGuid.h>
#include <Library/OpenMultiBootCoreLib.h>
#include <Library/OpenMultiBootPickerLib.h>

/*
 * Reference manifest: real platforms supply their own parsed multiboot.toml.
 * macOS (XNU) + Ubuntu (EFI) are persistent guarded primaries; the Ubuntu
 * rollback entry stays out of the main tiles' spotlight and is what the
 * anti-bootloop guard boots on escalation; Android is an action entry.
 */
static const struct omb_entry m_ref_entries[] = {
    { "macos",   "macOS",           OMB_ENTRY_XNU,    OMB_ROLE_PRIMARY,
      true, "EFI\\boot\\xnu.efi",   0, 0, 0, 0, OMB_ACTION_NONE,
      true, OMB_GUARD_AUTO, 0 },
    { "ubuntu",  "Ubuntu",          OMB_ENTRY_EFI,    OMB_ROLE_PRIMARY,
      true, "EFI\\ubuntu\\grub.efi", 0, 0, 0, 0, OMB_ACTION_NONE,
      true, OMB_GUARD_AUTO, "ubuntu-rb" },
    { "ubuntu-rb", "Ubuntu rollback", OMB_ENTRY_EFI,  OMB_ROLE_ROLLBACK,
      true, "EFI\\ubuntu\\rb.efi",  0, 0, 0, 0, OMB_ACTION_NONE,
      true, OMB_GUARD_AUTO, 0 },
    { "android", "Android",         OMB_ENTRY_ACTION, OMB_ROLE_PRIMARY,
      true, 0, 0, 0, 0, 0, OMB_ACTION_ANDROID,
      false, OMB_GUARD_NEVER, 0 },
};

static const struct omb_manifest m_ref_manifest = {
    OMB_MANIFEST_VERSION,
    { "macos", 5, OMB_PICKER_TEXT, false, 0u, 0u, 0u },   /* boot config */
    { OMB_BACKEND_UEFI_NVRAM, 0u, 0u, 0u, 0 },            /* control config */
    m_ref_entries,
    sizeof(m_ref_entries) / sizeof(m_ref_entries[0]),
};

/* ---- OMB_UI_OPS: ConOut text renderer (ASCII-safe, no Unicode box art) ---- */

static CHAR16 m_ui_buf[256];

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

static void ui_draw_frame(void *ctx, const struct omb_picker_view *view)
{
    EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *con = gST->ConOut;
    size_t i;

    (void)ctx;
    con->ClearScreen(con);
    con->SetAttribute(con, EFI_BACKGROUND_BLACK | EFI_TEXT_ATTR(EFI_LIGHTGRAY));
    Print(L"OpenMultiBoot boot selector\n\n");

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
    Print(L"OpenMultiBoot: %s\n", ascii_to_text(msg));
}

static const struct omb_ui_ops m_ui_ops = {
    NULL,             /* ctx unused: renderer writes gST->ConOut directly */
    ui_draw_frame,
    ui_banner,
};

/* ---- OMB_BACKEND_OPS: UEFI NVRAM OMBCv1 control cell + power/launch ---- */

static const EFI_GUID m_ctl_guid = OPENMULTIBOOT_CTL_VARIABLE_GUID;
#define CTL_VAR_NAME  L"OpenMultiBootCtl"
#define CTL_ATTRS     (EFI_VARIABLE_NON_VOLATILE | \
                       EFI_VARIABLE_BOOTSERVICE_ACCESS | \
                       EFI_VARIABLE_RUNTIME_ACCESS)

static int nvram_control_read(void *ctx, uint8_t raw[OMBC_V1_SIZE])
{
    UINTN size = OMBC_V1_SIZE;
    UINT32 attrs;
    EFI_STATUS status;
    (void)ctx;

    status = gRT->GetVariable(CTL_VAR_NAME, &m_ctl_guid, &attrs, &size, raw);
    if (status == EFI_NOT_FOUND) {
        /* Missing variable is a clean baseline, NOT an error: zero the cell
         * so ombc_v1_unpack decodes it as the canonical empty block. */
        ZeroMem(raw, OMBC_V1_SIZE);
        return 0;
    }
    if (EFI_ERROR(status) || (size != OMBC_V1_SIZE)) {
        return -1;
    }
    return 0;
}

static int nvram_control_write_verified(
    void *ctx, const uint8_t raw[OMBC_V1_SIZE])
{
    UINTN size = OMBC_V1_SIZE;
    UINT8 readback[OMBC_V1_SIZE];
    UINT32 attrs;
    EFI_STATUS status;
    (void)ctx;

    status = gRT->SetVariable(CTL_VAR_NAME, &m_ctl_guid, CTL_ATTRS,
                              OMBC_V1_SIZE, raw);
    if (EFI_ERROR(status)) {
        return -1;
    }
    /* Atomic read-back verification (CompareMem is BaseMemoryLib, allowed
     * here — only the picker library itself must be libc-free). */
    status = gRT->GetVariable(CTL_VAR_NAME, &m_ctl_guid, &attrs, &size, readback);
    if (EFI_ERROR(status) || (size != OMBC_V1_SIZE)) {
        return -1;
    }
    return (CompareMem(readback, raw, OMBC_V1_SIZE) == 0) ? 0 : -1;
}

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

static CHAR16 m_launch_path[OMB_PATH_MAX_LEN + 4u];

static void path_to_text(const char *path)
{
    size_t i;
    m_launch_path[0] = L'\\';
    for (i = 0u; (i < OMB_PATH_MAX_LEN) && (path[i] != '\0'); i++) {
        m_launch_path[i + 1u] = (CHAR16)(unsigned char)path[i];
    }
    m_launch_path[i + 1u] = L'\0';
}

static int be_launch(void *ctx, const struct omb_entry *entry)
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
    path_to_text(entry->path);

    status = gBS->LocateHandleBuffer(BySearchProtocol,
                                     &gEfiSimpleFileSystemProtocolGuid,
                                     0, &handles, &count);
    if (EFI_ERROR(status)) {
        return -1;
    }

    for (i = 0u; i < count; i++) {
        EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *fs = 0;
        EFI_FILE_PROTOCOL *root = 0;
        EFI_DEVICE_PATH_PROTOCOL *dp = 0;
        EFI_HANDLE image = 0;

        status = gBS->HandleProtocol(handles[i], &gEfiDevicePathProtocolGuid,
                                     (void **)&dp);
        if (EFI_ERROR(status) || (dp == 0)) {
            continue;
        }
        status = gBS->OpenProtocol(handles[i], &gEfiSimpleFileSystemProtocolGuid,
                                   (void **)&fs, gImageHandle, 0,
                                   EFI_OPEN_PROTOCOL_GET_PROTOCOL);
        if (EFI_ERROR(status) || (fs == 0)) {
            continue;
        }
        status = fs->OpenVolume(fs, &root);
        if (EFI_ERROR(status)) {
            continue;
        }

        status = gBS->LoadImage(TRUE, gImageHandle,
                                FileDevicePath(dp, m_launch_path), 0, &image);
        if (EFI_ERROR(status)) {
            continue;
        }
        status = gBS->StartImage(image, 0, 0);
        /* Normally StartImage never returns; if it does, the boot failed. */
        launched = EFI_ERROR(status) ? -1 : 0;
        break;
    }

    if (handles != 0) {
        FreePool(handles);
    }
    return launched;
}

static const struct omb_backend_ops m_backend_ops = {
    NULL,                        /* ctx */
    nvram_control_read,          /* control_read */
    nvram_control_write_verified,/* control_write_verified */
    0, 0,                        /* guard_read / guard_write_verified (OMBC) */
    0, 0,                        /* battery_mv / usb_present: unknown (0/0) */
    be_power_off,
    be_reboot,
    be_enter_fastboot,
    be_launch,
    0,                           /* payload_available: trust the manifest */
};

/* ---- Main loop ---- */

static struct omb_picker_session m_session;

static int result_is_terminal(enum omb_picker_result r)
{
    switch (r) {
    case OMB_PR_LAUNCH_STARTED:
    case OMB_PR_REBOOT_REQUESTED:
    case OMB_PR_SHUTDOWN_REQUESTED:
    case OMB_PR_REBOOT_TO_FASTBOOT:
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
    struct omb_picker_config cfg;
    enum omb_picker_status status;
    enum omb_picker_result result;
    uint32_t now_ms = 0u;

    (void)ImageHandle;
    (void)SystemTable;

    ZeroMem(&cfg, sizeof(cfg));
    cfg.manifest              = &m_ref_manifest;
    cfg.flavor                = OMB_CTRL_FLAVOR_OMBC_V1;
    cfg.sdam                  = 0;
    cfg.countdown_sec         = -1;  /* use manifest boot.timeout_sec */
    cfg.low_batt_threshold_mv = 0u;  /* -> OMB_GUARD_LOW_BATT_MV default */
    cfg.silent_fast_boot      = 0;

    status = omb_picker_init(&m_session, &cfg, &m_backend_ops, &m_ui_ops);
    if (status != OMB_PICK_OK) {
        Print(L"OpenMultiBoot init failed: %d\n", (int)status);
        return EFI_UNSUPPORTED;
    }

    /* Map ConIn keystrokes to the six logical picker events (Spec 03 §5.1);
     * each 50 ms stall iteration advances the monotonic ms clock. */
    for (;;) {
        EFI_INPUT_KEY key;
        enum omb_picker_event event = OMB_EVT_NONE;

        if (gST->ConIn->ReadKeyStroke(gST->ConIn, &key) == EFI_SUCCESS) {
            switch (key.ScanCode) {
            case SCAN_LEFT:
            case SCAN_UP:
                event = OMB_EVT_PREV;
                break;
            case SCAN_RIGHT:
            case SCAN_DOWN:
                event = OMB_EVT_NEXT;
                break;
            case SCAN_ESC:
                event = OMB_EVT_BACK;
                break;
            default:
                break;
            }
            if (event == OMB_EVT_NONE) {
                if ((key.UnicodeChar == CHAR_CARRIAGE_RETURN) ||
                    (key.UnicodeChar == L' '))
                {
                    event = OMB_EVT_CONFIRM;
                } else if (key.UnicodeChar == CHAR_BACKSPACE) {
                    event = OMB_EVT_BACK;
                }
            }
        }

        omb_picker_feed(&m_session, event, now_ms);
        result = omb_picker_poll(&m_session, now_ms);
        if (result_is_terminal(result)) {
            break; /* reset/shutdown dispatched, or the payload is running */
        }
        gBS->Stall(50000u);
        now_ms += 50u;
    }

    return EFI_SUCCESS;
}
