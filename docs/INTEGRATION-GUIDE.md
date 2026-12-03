# OpenArmBoot 板级移植与硬件集成指南 (Board Integration Guide)

> 本指南面向需要把 [OpenArmBootPickerLib](../edk2/OpenArmBootPkg/Library/OpenArmBootPickerLib/OpenArmBootPickerLib.c)
> 移植到新板卡（UEFI 平板、ARM64 PC、Apple Silicon、树莓派等）的固件工程师。
> 选择器状态机本身与硬件、UI 完全解耦，所有硬件依赖通过两张注入的函数表
> （vtable）进入：`OAB_BACKEND_OPS`（控制存储 / 电源动作 / 启动 OS）与
> `OAB_UI_OPS`（画面渲染与横幅输出）。
>
> *EN: This guide targets firmware engineers porting the hardware-agnostic
> picker to a new board. The picker state machine consumes two injected
> vtables: `OAB_BACKEND_OPS` (control storage, power actions, OS launch)
> and `OAB_UI_OPS` (frame rendering, banners).*

相关规范：[Spec 01](../spec/v1.0/01-architecture-and-manifest.md) ·
[Spec 02](../spec/v1.0/02-boot-control-and-health-guard.md) ·
[Spec 05](../spec/v1.0/05-security-and-conformance.md) ·
[一致性认证](./CONFORMANCE.md)

---

## 1. 使用 `boards/template/` 复制并填写 (Copy-and-fill the BSP template)

**中文**：从 [boards/template/](../boards/template/README.md) 开始：

1. `cp -r boards/template boards/<你的板名>`；
2. 把 `oab_backend_template.c` 改名为板级后端文件名，逐个替换 `TODO(board)`
   桩函数为真实硬件调用（块 I/O、电量计、VBUS 检测、电源/复位、
   `LoadImage`/`StartImage` 或预启动跳转）；
3. 只实现你所选控制 flavor 对应的钩子（见第 3 节）；
4. 填写 `board.toml`（替换全部 `<FILL_ME>`），写好自己的 `armboot.toml`
   并用 [tools/armboot_validate.py](../tools/armboot_validate.py) 校验；
5. 模板必须始终可独立编译，便于对照 diff：

   ```bash
   cc -std=c11 -Wall -Wextra -Werror -pedantic -Iinclude \
      -Iedk2/OpenArmBootPkg/Library/OpenArmBootPickerLib \
      -c boards/template/oab_backend_template.c
   ```

**EN**: copy `boards/template/` (annotated
[oab_backend_template.c](../boards/template/oab_backend_template.c),
[board.toml](../boards/template/board.toml),
[armboot.example.toml](../boards/template/armboot.example.toml)),
replace every `TODO(board)` stub with real hardware calls, implement only
the hooks your chosen flavor needs, fill `board.toml`, and validate your
manifest with `tools/armboot_validate.py`. The template must keep
compiling standalone so you can diff against it.

现成可复用的便携后端（可直接链接而不必自己写）：

- [generic-uefi-esp](../boards/generic-uefi-esp/README.md) — OABCv1 控制块
  存放在 FAT32 ESP 固定区域（任何 UEFI 平台只需注入块 I/O）。
- [qualcomm-sdam-v2](../boards/qualcomm-sdam-v2/README.md) — PMIC SDAM 内的
  1 字节启动标志 + 1 字节守卫（任何 Qualcomm SPMI 平台只需注入单字节传输）。

[Raspberry Pi CM5 / TypixDeck](../boards/raspberrypi-cm5/README.md)
提供可选的 AArch64 UEFI 构建配置，通过启动卷上的 OABCv1 文件在
Raspberry Pi OS 和 Ubuntu 之间切换。

## 2. 把两张 vtable 接入 `oab_picker_init()` (Wiring into oab_picker_init)

**中文**：会话与全部支撑结构必须是静态存储且在 `oab_picker_init()` 之后不可
移动（头文件契约）。标准接线：

```c
#include "OpenArmBootPickerLib.h"

static struct oab_picker_session  session;   /* 静态，init 后不得移动 */
static struct oab_backend_ops     backend;   /* ctx 指向板级后端上下文 */
static struct oab_ui_ops          ui;

static const struct oab_manifest *manifest = parse_armboot_toml();

struct oab_picker_config cfg;
memset(&cfg, 0, sizeof(cfg)); /* 仅示意；后端 .c 本身零 libc */
cfg.manifest      = manifest;
cfg.flavor        = OAB_CTRL_FLAVOR_OABC_V1; /* 或 OAB_CTRL_FLAVOR_SDAM_V2 */
cfg.sdam          = (cfg.flavor == OAB_CTRL_FLAVOR_SDAM_V2) ? &sdam_map : 0;
cfg.countdown_sec = -1;                      /* 负值 = 采用清单 boot.timeout */
cfg.silent_fast_boot = 0;

oab_picker_init(&session, &cfg, &backend, &ui);
for (;;) {
    enum oab_picker_result r = oab_picker_poll(&session, now_ms);
    /* 从按键/触摸/电源键映射逻辑事件后 oab_picker_feed(&session, evt, now_ms) */
}
```

`oab_picker_init()` 会：读取控制状态 → 严格拒绝外来/损坏控制单元（只读，
绝不写回）→ 在任何启动之前原子消费待处理的 `ONE_SHOT` → 解析初始焦点 →
为受守卫的自动启动项武装防死循环守卫 → 绘制首帧。

**EN**: all session state must be static and must not move after init
(header contract). Fill `struct oab_picker_config`, then call
`oab_picker_init(session, cfg, backend, ui)`; poll `now_ms` from the main
loop and feed logical events. Init reads the control cell, strictly refuses
foreign/corrupt cells (read-only, never written back), atomically consumes
a pending ONE_SHOT *before* any launch, resolves initial focus, arms the
anti-bootloop guard for guarded auto-boot entries and draws the first frame.

## 3. 钩子需求矩阵与 NULL 语义 (Required hooks and NULL semantics)

**中文**：以下矩阵逐条对照选择器源码核实（见
[OpenArmBootPickerLib.c](../edk2/OpenArmBootPkg/Library/OpenArmBootPickerLib/OpenArmBootPickerLib.c)
的 NULL 处理路径）。**最小必需集**：

| Flavor | 必需（NULL 会导致该 flavor 失效） |
| --- | --- |
| `OABC_V1` | `control_read` + `control_write_verified` + `launch` + `reboot`/`power_off` 至少其一 |
| `SDAM_V2` | `guard_read` + `guard_write_verified` + `launch` + `reboot`/`power_off` 至少其一 |

可选钩子的 NULL 降级行为：

| 钩子 | NULL 时的选择器行为 |
| --- | --- |
| `control_read` | 视为“控制不可用”：整个会话拒绝控制单元，永不写控制 |
| `control_write_verified` | 所有控制写入失败（`-1`） |
| `guard_read` | SDAM flavor 走同样的拒绝路径 |
| `guard_write_verified` | 所有 SDAM 标志/守卫写入失败 |
| `battery_mv` | 上报 0 mV = 电压未知，守卫按“不低于阈值”处理 |
| `usb_present` | 上报 0 = 不在位：守卫触发时按安全选择 HALT_SHUTDOWN |
| `power_off` | 回退到 `reboot`；若二者皆为 NULL 则跳过电源动作 |
| `reboot` | 复位动作被跳过（Android 一次性动作与守卫停机不生效） |
| `enter_fastboot` | 回退到 `reboot` |
| `launch` | 每次启动都“失败”（返回 `-1`），进入回退链 |
| `payload_available` | 完全信任清单 |
| `ui` / `draw_frame` / `banner` | 完全安全：只是没有任何渲染 |

**所有写路径必须原子地带读回校验**：写 → 读回 → 逐字节比对 → 只有完全一致
才返回 0。这是 Spec 05 的安全写入规程，选择器在守卫未提交前绝不启动。

**EN**: every write path MUST be atomic with read-back verification (write,
read back, byte-for-byte compare, only then return 0). The matrix above was
verified hook-by-hook against the picker source; the minimal non-NULL set
is `control_read` + `control_write_verified` + `launch` + one of
`reboot`/`power_off` (OABCv1) or `guard_read` + `guard_write_verified` +
`launch` + one of `reboot`/`power_off` (SDAM v2). Everything else may be
NULL with the documented degradation.

## 4. 控制 flavor 选择：OABCv1 ESP vs SDAM v2 (Control flavor selection)

**中文**：

- **OABCv1（64 字节控制块，含 CRC-32）** —— 见
  [oabc_v1.h](../include/openarmboot/oabc_v1.h)。适用：UEFI NVRAM、
  pstore、或 FAT32 ESP 上的固定区域文件。清单里
  `control.backend = "esp-file"`；后端把 64 字节线格式原样透传，
  `oabc_v1_unpack`、CRC 校验与损坏拒绝都由选择器完成。
  参考实现：[oab_esp_backend.h](../boards/generic-uefi-esp/oab_esp_backend.h) /
  [oab_esp_backend.c](../boards/generic-uefi-esp/oab_esp_backend.c)。
- **SDAM v2（PMIC 内 1 字节标志 + 1 字节守卫）** —— 见
  [bootflag.h](../include/openarmboot/bootflag.h) /
  [bootguard.h](../include/openarmboot/bootguard.h)。适用：需要预启动
  （bootloader/ABL）与 UEFI 共享同一存储的 Qualcomm 类设备。清单里
  `control.backend = "sdam-v2"`，`cfg.flavor = OAB_CTRL_FLAVOR_SDAM_V2`，
  且**必须**提供 `struct oab_sdam_mapping`（v2 字段 → 条目 id 双向映射，
  once 按 `enum oab_once_field` 0..3 索引，default 按 `enum oab_default_field`
  0..3 索引）。参考实现：
  [oab_sdam_backend.h](../boards/qualcomm-sdam-v2/oab_sdam_backend.h) /
  [oab_sdam_backend.c](../boards/qualcomm-sdam-v2/oab_sdam_backend.c)。

外来值规则（两种 flavor 相同）：不属于本规范编码的字节**绝不写入**；选择器
横幅提示并进入只读拒绝模式，回退到清单 `boot.default`。

**EN**: choose OABCv1 (64-byte CRC-32 block in NVRAM/pstore/ESP-file) or
SDAM v2 (flag + guard bytes in PMIC SDAM, requires `cfg.sdam` field→id
mapping). The raw wire bytes pass through untouched; unpacking, CRC and the
strict refusal belong to the picker. Foreign (non-owned) bytes are never
written: the picker banners, refuses the cell read-only and falls back to
the manifest `boot.default`.

## 5. 健康守卫语义 (Guard semantics)

**中文**：预启动防死循环守卫字节（SDAM `0x4A`，OABCv1 flavor 里映射为控制块
的 `guard_fail_count`/`flags`）状态机（Spec 02）：

```
0x00 --(正常首次启动)--> 0x51   计数=1，启动主系统（守卫先写、后启动）
0x51 --(失败1次且有有效回滚)--> 0x56   计数=2 | USING_ROLLBACK，启动回滚项
0x51 --(失败1次无回滚)----> 停机分流
0x56 --(回滚也失败, 计数>=2)--> 停机分流
停机分流: 插线(USB 在位)且电量 >= 3600 mV（或电压未知=0）
            -> HALT_FASTBOOT（bootloader 原因 + 冷复位）
          拔线 或 0 < 电量 < 3600 mV
            -> HALT_SHUTDOWN（保护电池的安全关机）
停机时: 写 0x58 = 计数清零 | LAST_FAILED —— 防止锁死下次手动开机；
        手动再开机时 count=0 -> 重新写 0x51 正常启动。
低电量绝对优先: 电压可读且 < 阈值(默认 3600 mV)时即使插线也强制 SHUTDOWN。
外来守卫字节(非 0x00/0x5x): 只读旁路，绝不写入。
健康解除: OS 达到里程碑(如 systemd/launchd)且存活 guard_timeout_sec 后，
          OS 把 0x51/0x56 清回 0x00。
```

阈值可通过 `cfg.low_batt_threshold_mv`（0 → `OAB_GUARD_LOW_BATT_MV` = 3600）
或清单 `boot.low_battery_mv` 覆盖。

**EN**: the guard escalates `0x00 -> 0x51 -> 0x56 -> 0x58`; after two failed
attempts it splits by power state — USB present and battery >= 3600 mV
(or voltage unknown) halts to fastboot, otherwise (unplugged or
`0 < mv < 3600`) it shuts down. Low battery has absolute priority: a readable
voltage below the threshold forces SHUTDOWN even with USB connected. The
halt always resets the count to 0 with `LAST_FAILED` (writes `0x58`) so the
next manual power-on is never locked out; a foreign guard byte is a read-only
bypass that is never written. The in-OS health milestone + `guard_timeout_sec`
window disarms `0x51/0x56 -> 0x00`.

## 6. 验证清单 (Verification checklist)

**中文**：交付前逐项完成：

1. **编译**（模板 + 板级后端 + 测试，全部 `-Werror`）：

   ```bash
   cc -std=c11 -Wall -Wextra -Werror -pedantic -Iinclude \
      -Iedk2/OpenArmBootPkg/Library/OpenArmBootPickerLib \
      -fsanitize=address,undefined \
      tests/c/test_backends.c boards/generic-uefi-esp/oab_esp_backend.c \
      boards/qualcomm-sdam-v2/oab_sdam_backend.c src/core/oab_core.c \
      edk2/OpenArmBootPkg/Library/OpenArmBootPickerLib/OpenArmBootPickerLib.c \
      -o build/test_backends && ./build/test_backends
   ```

2. **清单校验**：`python3 tools/armboot_validate.py <你的 armboot.toml>`
   必须输出 `[VALID]`。
3. **全套主机测试**：`make test`（含 freestanding 零 libc 符号检查、
   `test_core_c11`、`test_picker_c11`、Python 一致性套件）。
4. **板级后端主机测试**：[tests/c/test_backends.c](../tests/c/test_backends.c)
   输出 `ALL TESTS PASSED (N)`。
5. **实机检查**：外来字节拒写（人工注入 0x13/0x77 后确认零写入）、损坏 ESP
   区域回退清单默认、一次性消费先于启动、守卫 0x51/0x56/0x58 落盘、
   低电量强制关机、停机后手动开机不被锁死。
6. **隐私审计**：仓库内不出现设备序列号、PPID 之外的专有固件细节、
   构建产物的绝对本地路径（CI 会对每个被跟踪文件做 grep）。
7. 对照 [CONFORMANCE.md](./CONFORMANCE.md) 自评认证级别并保存证据。

**EN**: before shipping — compile everything with `-Werror` + sanitizers,
validate the manifest (`[VALID]`), run `make test` and the backend host
suite (expects `ALL TESTS PASSED (N)`), then verify on hardware: foreign
bytes never written, corrupt ESP region falls back to the manifest default,
one-shot consumed before launch, guard bytes 0x51/0x56/0x58 land on disk,
low battery forces shutdown, a manual power-on after a halt is not locked
out, and the privacy grep stays clean.

## 7. 常见问题 (FAQ)

- **Q: 能否不写 UI？** 可以：`ui`、`draw_frame`、`banner` 均可为 NULL，
  选择器照常运行（无渲染）。
- **Q: 预启动（非 UEFI）环境怎么用 SDAM v2？** 直接用
  `oab_sdam_flag_apply()` / `oab_sdam_guard_step()` 编解码助手，不必链接
  选择器；48 字节 Decision Record（`oab_decision_record_*`）把决策交接给
  UEFI 选择器。
- **Q: 会话可以同时在栈上移动吗？** 不可。会话指针是选择器内部固定侧表的
  键；`oab_picker_deinit()` 之后才能安全复用同一块静态存储。

---

*参见：[CONFORMANCE.md](./CONFORMANCE.md) ·
[boards/template/README.md](../boards/template/README.md) ·
[examples/armboot-minimal.toml](../examples/armboot-minimal.toml)*
