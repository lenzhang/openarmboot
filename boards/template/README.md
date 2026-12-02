# Board BSP Template (copy-and-fill)

This directory is the canonical starting point for porting OpenMultiBoot to a
new board. Copy the whole directory, then fill in the hardware calls.

## Files

| File | Purpose |
| --- | --- |
| `omb_backend_template.c` | Annotated `OMB_BACKEND_OPS` / `OMB_UI_OPS` skeleton with TODO stubs. |
| `board.toml` | Board metadata template (name, arch, control flavor, ESP paths, guard policy). |
| `multiboot.example.toml` | Minimal valid boot manifest (passes `tools/multiboot_validate.py`). |

## How to copy and fill

1. Copy the directory: `cp -r boards/template boards/<myboard>`.
2. Rename `omb_backend_template.c` to `omb_<myboard>_backend.c` and replace
   every `TODO(board)` stub with the real hardware calls (block I/O, fuel
   gauge, VBUS detect, power/reset, `LoadImage`/`StartImage` or pre-OS jump).
3. Pick ONE control flavor and implement only its hooks:
   - `ombc-v1` (64-byte control block): `control_read` +
     `control_write_verified` + `launch` + at least one of `reboot`/`power_off`.
   - `sdam-v2` (1-byte flag + guard in PMIC SDAM): `guard_read` +
     `guard_write_verified` + `launch` + at least one of `reboot`/`power_off`.
   Every write path MUST be atomic with read-back verification before
   returning success. Optional hooks (`battery_mv`, `usb_present`,
   `enter_fastboot`, `payload_available`, the whole UI vtable) may stay NULL;
   the NULL semantics table in the template header comment explains the
   resulting picker behaviour.
4. Fill `board.toml` (replace every `<FILL_ME>`), keeping it valid TOML.
5. Write your `multiboot.toml` and validate it:

   ```bash
   python3 tools/multiboot_validate.py boards/<myboard>/multiboot.toml
   ```

6. Wire the vtables into the picker session:

   ```c
   omb_picker_init(&session, &cfg, &backend_ops, &ui_ops);
   ```

   See [../../docs/INTEGRATION-GUIDE.md](../../docs/INTEGRATION-GUIDE.md) for
   the full wiring walkthrough, flavor selection and guard semantics.

## Compile check

The template must keep compiling as-is (so integrators can diff against it):

```bash
cc -std=c11 -Wall -Wextra -Werror -pedantic -Iinclude \
   -Iedk2/OpenMultiBootPkg/Library/OpenMultiBootPickerLib \
   -c boards/template/omb_backend_template.c -o /tmp/omb_template.o
```

Ready-made portable backends that you can link instead of writing your own:
[generic-uefi-esp](../generic-uefi-esp/README.md) (OMBCv1 on a FAT32 ESP) and
[qualcomm-sdam-v2](../qualcomm-sdam-v2/README.md) (SDAM v2 flag + guard).
