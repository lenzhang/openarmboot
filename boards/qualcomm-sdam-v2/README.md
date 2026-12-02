# Generic Qualcomm SPMI SDAM v2 Backend Adapter

A vendor-neutral `OAB_BACKEND_OPS` adapter implementing the SDAM v2 control
flavor (Spec 02 Profile A): a 1-byte boot flag and a 1-byte anti-bootloop
guard living inside a PMIC SDAM region. All byte semantics come exclusively
from the public codecs in [../../include/openarmboot/bootflag.h](../../include/openarmboot/bootflag.h)
and [../../include/openarmboot/bootguard.h](../../include/openarmboot/bootguard.h)
— the adapter adds no vendor-private register layout, no device serials and
no proprietary protocol internals. The only hardware constants are the two
documented cell offsets (default `0x49` flag / `0x4A` guard under the public
`OAB_BOOTFLAG_DEFAULT_PPID`).

## Files

| File | Purpose |
| --- | --- |
| `oab_sdam_backend.h` | Adapter contract: injected cell transport + platform hooks. |
| `oab_sdam_backend.c` | Zero-libc, zero-heap implementation of the SDAM v2 flavor. |
| `board.toml` | Board metadata (SDAM PPID + cell offsets, guard policy). |
| `armboot.example.toml` | Minimal valid manifest (`backend = "sdam-v2"`). |

## Wiring (any Qualcomm SPMI board)

1. Provide the raw one-byte cell transport:

   ```c
   static int my_read_cell(void *ctx, unsigned offset, uint8_t *out);
   static int my_write_cell(void *ctx, unsigned offset, uint8_t value);

   static struct oab_sdam_cell_ops g_cells = {
       .ctx          = &my_pmic_ctx,
       .read_cell    = my_read_cell,   /* SPMI register read of one byte */
       .write_cell   = my_write_cell,  /* SPMI register write of one byte */
       .flag_offset  = OAB_BOOTFLAG_DEFAULT_OFFSET, /* 0x49 */
       .guard_offset = OAB_GUARD_DEFAULT_OFFSET,    /* 0x4A */
   };
   ```

2. Fill the platform hooks you actually have (any may be NULL):
   `battery_mv`, `usb_present`, `power_off`, `reboot`, `enter_fastboot`,
   `launch`, `log`.

3. Build the vtable and start the picker session (static storage only):

   ```c
   static struct oab_sdam_ctx      g_sdam_ctx; /* zeroed at start */
   static struct oab_backend_ops   g_backend;

   g_sdam_ctx.cells = &g_cells;
   g_sdam_ctx.platform = &g_platform; /* your oab_sdam_platform_ops */
   g_sdam_ctx.low_batt_threshold_mv = 0u; /* 0 -> OAB_GUARD_LOW_BATT_MV */
   oab_sdam_backend_fill_ops(&g_backend, &g_sdam_ctx);

   cfg.flavor = OAB_CTRL_FLAVOR_SDAM_V2;
   cfg.sdam   = &my_sdam_mapping; /* field -> entry-id map, REQUIRED */
   oab_picker_init(&session, &cfg, &g_backend, &ui_ops);
   ```

Every write is atomic with read-back verification inside the adapter
(write byte, read byte back, accept only an exact match), and a foreign
guard byte in the guard cell causes the whole `(flag, guard)` write to be
refused — the foreign byte is never overwritten.

## Codec-level helpers (pre-OS use without the picker)

- `oab_sdam_flag_apply(ctx, req, &new_flag)` — applies a writer request
  (`enum oab_bootflag_req`) to the flag cell via `oab_bootflag_apply` and
  verified-writes `(new_flag, current_guard)`; refuses foreign flags and
  foreign guard bytes without any write.
- `oab_sdam_guard_step(ctx, has_rollback, &decision)` — evaluates one
  transition via `oab_guard_next_action` using the injected battery/USB
  sensors and commits the resulting guard byte through the guard cell only
  (the flag cell is untouched). Drives the documented
  `0x00 -> 0x51 -> 0x56 -> 0x58` escalation and the low-battery
  (< 3600 mV) forced shutdown.

## Verify

```bash
python3 tools/armboot_validate.py boards/qualcomm-sdam-v2/armboot.example.toml
python3 -m unittest discover -s tests    # host conformance suites
```

Host unit tests for this adapter live in
[../../tests/c/test_backends.c](../../tests/c/test_backends.c); see
[../../docs/INTEGRATION-GUIDE.md](../../docs/INTEGRATION-GUIDE.md) for the
full porting walkthrough.
