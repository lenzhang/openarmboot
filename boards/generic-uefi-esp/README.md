# Generic UEFI ESP Backend (portable OMBCv1 flavor)

A complete, portable `OMB_BACKEND_OPS` implementation of the OMBCv1 control
flavor (Spec 02 Profile B): the 64-byte control block lives as a fixed
region at the start of one block on a FAT32 EFI System Partition. The
backend is fully freestanding-friendly — zero libc calls, zero heap, all
state in caller-owned static storage — so the SAME `.c` compiles unchanged
for UEFI DXE/BDS firmware and for host unit tests with a RAM disk.

## Files

| File | Purpose |
| --- | --- |
| `omb_esp_backend.h` | Backend contract: injected block transport + platform hooks. |
| `omb_esp_backend.c` | Zero-libc, zero-heap implementation of the OMBCv1 ESP flavor. |
| `board.toml` | Board metadata (ESP path, control LBA, guard policy). |
| `multiboot.example.toml` | Minimal valid manifest (`backend = "esp-file"`). |

## Integration steps (any UEFI platform)

1. Expose the fixed control region as block I/O. The pre-allocated,
   contiguous file `EFI/OpenMultiBoot/ombc.bin` is mapped to LBAs relative
   to the ESP partition start; the first byte of the file is `control_lba`.
   Wrap `EFI_BLOCK_IO_PROTOCOL` (or your platform's block layer):

   ```c
   static int my_read_blocks(void *ctx, uint64_t lba, uint8_t *buf, uint32_t count);
   static int my_write_blocks(void *ctx, uint64_t lba, const uint8_t *buf, uint32_t count);

   static struct omb_esp_io_ops g_io = {
       .ctx          = &my_block_ctx,
       .read_blocks  = my_read_blocks,   /* EFI_BLOCK_IO_PROTOCOL ReadBlocks */
       .write_blocks = my_write_blocks,  /* EFI_BLOCK_IO_PROTOCOL WriteBlocks */
       .control_lba  = 2048u,            /* first LBA of the control region */
   };
   ```

   The 64-byte OMBCv1 block is stored at the start of the block at
   `control_lba`; the rest of that dedicated block is zero padding. The
   block size may be 512 bytes or larger (`count = 1` is always used).

2. Fill the platform hooks you actually have — `battery_mv`, `usb_present`,
   `power_off`, `reboot`, `enter_fastboot`, `launch` (LoadImage/StartImage
   or chainload), `log`. Any hook may be NULL; the picker's NULL semantics
   then degrade the corresponding behaviour (see
   [../../docs/INTEGRATION-GUIDE.md](../../docs/INTEGRATION-GUIDE.md)).

3. Build the vtable and start the picker session (static storage only,
   nothing may move after `omb_picker_init`):

   ```c
   static struct omb_esp_ctx    g_esp_ctx;   /* zeroed at start */
   static struct omb_backend_ops g_backend;

   g_esp_ctx.io = &g_io;
   g_esp_ctx.platform = &g_platform; /* your omb_esp_platform_ops */
   omb_esp_backend_fill_ops(&g_backend, &g_esp_ctx);

   cfg.flavor = OMB_CTRL_FLAVOR_OMBC_V1;
   omb_picker_init(&session, &cfg, &g_backend, &ui_ops);
   ```

The raw 64-byte wire buffer is passed through unmodified on read: the
picker performs `ombc_v1_unpack`, the CRC-32 check and the strict
corrupt-cell refusal (a corrupt or unreadable region is never written back).
Every write is atomic with read-back verification
(write block, read it back, byte-for-byte compare) per the Spec 05
safe-write protocol; a read-back mismatch returns `OMB_ESP_ERR_VERIFY`
and the picker refuses the control cell instead of launching.

## Verify

```bash
python3 tools/multiboot_validate.py boards/generic-uefi-esp/multiboot.example.toml
python3 -m unittest discover -s tests    # host conformance suites
```

Host unit tests for this backend live in
[../../tests/c/test_backends.c](../../tests/c/test_backends.c).
