# picker-sim — 主机侧选择器模拟器 (OpenMultiBoot Phase 4 / WP3)

`picker-sim` 是围绕 [OpenMultiBootPickerLib](../edk2/OpenMultiBootPkg/Include/Library/OpenMultiBootPickerLib.h)
(规格 01/02/03 选择器状态机) 的 C11 主机模拟器，供端到端 (E2E) 一致性测试以脚本方式驱动。
它通过两张 vtable (`OMB_BACKEND_OPS` / `OMB_UI_OPS`) 注入模拟后端与假时钟，本身零 sleep、零线程、
完全确定性；后端钩子直接复用 [omb_core.c](../src/core/omb_core.c) 的 OMBCv1 编解码与
[bootguard.h](../include/openmultiboot/bootguard.h) 的反启动循环守卫语义。

## 固定清单 (in-memory manifest)

模拟器内置 4 条目清单（id 固定）：

| id        | type    | 持久 | 守卫                    |
|-----------|---------|------|-------------------------|
| `macos`   | xnu     | 是   | auto（纳入健康守卫）    |
| `ubuntu`  | linux   | 是   | auto（纳入健康守卫）    |
| `windows` | windows | 是   | never（严格一次性）     |
| `android` | action  | 否   | action（一次性 + reboot）|

## 精确编译命令

```sh
cc -std=c11 -Wall -Wextra -Werror -pedantic -Iinclude \
   -Iedk2/OpenMultiBootPkg/Library/OpenMultiBootPickerLib \
   tools/picker_sim.c \
   edk2/OpenMultiBootPkg/Library/OpenMultiBootPickerLib/OpenMultiBootPickerLib.c \
   src/core/omb_core.c -o build/picker-sim
```

源码见 [tools/picker_sim.c](../tools/picker_sim.c)。

## CLI 契约

```
picker-sim [options]
  --backend esp-file --state-file PATH   真实 64 字节 OMBCv1 文件后端（缺文件 = 全零基线；每次写入强制读回校验）
  --backend sdam [--mock-flag HEX] [--mock-guard HEX]
                                         内存 SDAM v2 模拟（0x49 启动旗标 + 0x4A 守卫；接受 0xNN 或十进制）
  --default ID        清单 boot.default（默认 macos；ID 必须是上表 4 个之一）
  --auto ID           倒计时到期无输入时自动启动该 id（= 覆盖清单 boot.default）
  --timeout SEC       倒计时覆盖；0 = 静默立即启动；负值 = 使用清单 boot.timeout
  --once ID           轮询前经 omb_picker_set_next 预置一次性切换（为下一次启动持久化）
  --set-default ID    轮询前经 omb_picker_set_default 预置默认项（严格策略，见下）
  --script "T1,T2,..."  确定性脚本输入（固定假时间戳，见语法）
  --battery-mv MV     注入电池电压（守卫判定；0 = 未知 = 不低）
  --usb               注入 USB 存在（守卫判定）
  --fail-launch       下一次 launch() 返回失败（走 launch_failed 回退路径）
  -h, --help          用法
```

## 事件行语法 (stdout)

每次终端状态恰好打印一行事件，外加最终 `result=<name>` 行：

```
event=launch id=<id>          启动已派发（terminal）
event=launch_failed id=<id>   launch 报告失败，回退已上弦
event=reboot id=<id>          android 一次性 / reset 动作 reboot
event=power_off               低电池或无 USB 的守卫停机
event=fastboot                守卫停机到 fastboot
event=idle                    无可启动目标，无限等待输入
event=control_write           esp-file：OMBCv1 写+读回校验成功（含守卫提交与一次性消费）
event=guard_write flag=0x.. guard=0x..   sdam：(旗标, 守卫) 写校验成功
banner=<text>                 选择器横幅（拒绝/回退提示，辅助断言）
error=<name>                  picker 状态码映射（policy | control_io | arg | no_manifest | no_entries | manifest_invalid）
result=launch | launch_failed | reboot | shutdown | fastboot | idle | running
```

## 退出码（主机工具契约）

| 码 | 含义 |
|----|------|
| 0  | 干净到达终端状态（launch / reboot / shutdown / fastboot） |
| 1  | 用法错误，或清单/picker 参数错误（ARG / 无清单 / 无条目） |
| 2  | 会话结束但未到达终端状态（running / idle） |
| 3  | picker 策略拒绝（`OMB_PICK_ERR_POLICY`，如 `--set-default windows`） |
| 4  | `--fail-launch` 报告的启动失败（launch_failed） |
| 5  | 控制存储 I/O 或读回校验失败（`OMB_PICK_ERR_CONTROL_IO`） |

严格默认策略：只有启用且持久化的 XNU/Linux/EFI 主条目可作持久默认；
`windows`、`android` 与回退角色一律以退出码 3 拒绝（与选择器库一致）。

## 脚本语法 (--script)

逗号分隔的 token，每个 token 推进固定假时钟后 `omb_picker_poll(now_ms)`：

- `prev` / `next` — 移动焦点（循环）；首个按键永久取消倒计时（规格 03 §4）
- `back` — 切换完整诊断菜单
- `tick` — 帧 tick（不取消倒计时）
- `wait:MS` — 时钟前进 MS 毫秒后轮询（用于触发倒计时到期）
- `confirm:ID` — 将焦点移到该 id（PREV/NEXT 最短路径）后派发 CONFIRM

## 与 multibootctl 的端到端闭环

E2E 测试（[tests/e2e/test_e2e_lifecycle.py](../tests/e2e/test_e2e_lifecycle.py)）用
[multibootctl](../src/multibootctl/multibootctl.c)（规格 04）写控制块，再用 picker-sim 模拟一次开机，
验证一次性消费、守卫上弦 (0x51→0x56→0x58)、低电池关机覆盖、fastboot 停机与
[Spec 06 TUI](../tools/startup_disk_tui.py) 的读回双契约。

---

## English summary

`picker-sim` is a deterministic host simulator around the UEFI picker state machine.
It builds a fixed 4-entry manifest (`macos` xnu guarded, `ubuntu` linux guarded,
`windows` unguarded, `android` action), accepts the flags documented above, and prints
one event line per terminal state plus a final `result=<name>` line. The `esp-file`
backend is the same 64-byte OMBCv1 file contract multibootctl uses (missing file =
zeroed baseline, every write read-back verified); the `sdam` backend keeps the flag
(0x49) and guard (0x4A) bytes in memory. Exit codes: 0 = clean terminal state
(launch/reboot/shutdown/fastboot), 1 = usage, 2 = no terminal state reached,
3 = policy refusal, 4 = boot failure (`--fail-launch`), 5 = control I/O or
read-back mismatch. Scripts (`--script "prev,next,confirm:ubuntu,wait:5000"`) feed
logical input events against a fixed fake clock; `wait:MS` triggers countdown expiry.
