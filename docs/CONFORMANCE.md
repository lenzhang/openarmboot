# OpenMultiBoot v1.0 一致性认证徽章 (Conformance Badge)

> 中文为主，附英文要点。分级定义与 MUST/SHOULD 约束的原文见
> [Spec 05 §4](../spec/v1.0/05-security-and-conformance.md)。

## 1. 官方徽章定义 (Official badge)

**中文**：本仓库定义唯一官方徽章 **“OpenMultiBoot v1.0 Conformance Badge”**，
采用**自我认证 (self-certification)** 模式：项目方依据本文件的清单逐项自查并
公开证据命令与输出，不存在第三方发证机构。徽章标注格式：

```
OpenMultiBoot v1.0 Conformance Badge — Level N (Core | Guarded | Full Multi-OS)
```

- `Level 1 (Core)`：基础合规；
- `Level 2 (Guarded)`：可靠防变砖；
- `Level 3 (Full Multi-OS)`：全功能多系统。

徽章名称、级别名与徽章措辞**不得改写**（不允许 “OpenMultiBoot compatible”
之类的自造变体）。

**EN**: A single official badge, self-certified by the project against the
checklist below, published together with the exact evidence commands and
their outputs. The badge name and level names are fixed; no third-party
issuing body, no reworded “compatible” variants.

## 2. 自我认证清单 (Self-certification checklist)

### Level 1 — Core (基础合规)

- [ ] 完整解析并遵循 `multiboot.toml` v1 Schema 与语义不变量：
      `python3 tools/multiboot_validate.py <manifest>` 输出 `[VALID]`
      （工具：[multiboot_validate.py](../tools/multiboot_validate.py)）。
- [ ] 出厂分区零侵入与路径穿越防护（无 `..`、无盘符；ESP 相对路径）。
- [ ] 确定性默认条目启动、超时/静默快启 (`timeout = 0`) 与文本回退菜单。
- [ ] C11 参考库与选择器在 `-std=c11 -Wall -Wextra -Werror -pedantic` 下
      零警告编译；freestanding 目标零 libc 符号（`make test-freestanding`）。
- [ ] 主机测试全绿：`make test`。

*EN: manifest schema + semantic invariants validated (`[VALID]`); path
traversal and stock-partition protection; deterministic default boot,
timeout/silent fast boot and text fallback; zero-warning C11 builds and a
zero-libc freestanding object; the full host test suite passes.*

### Level 2 — Guarded (可靠防变砖)

在满足 Level 1 全部条目的基础上：

- [ ] 实现 Spec 02 启动控制 ABI：`ONE_SHOT` 原子消费（先写回、后启动）、
      `DEFAULT` 持久化、外来值拒写、全部写路径读回校验。
- [ ] 实现预启动防死循环守卫：失败 1 次自动回滚（`0x51 -> 0x56`），失败 2 次
      按插线/电量分流 Fastboot 或安全关机（`< 3600 mV` 强制关机），停机写
      `0x58` 复位计数防锁死（见
      [INTEGRATION-GUIDE.md §5](./INTEGRATION-GUIDE.md)）。
- [ ] 实现系统内健康里程碑与看门狗解除（`0x51/0x56 -> 0x00`）。
- [ ] 字节级编解码与主机 FSM 证据：Python 套件 Suite B/C/D 全绿，C 核心测试
      与 C↔Python 位精确对齐全绿。

*EN: on top of Level 1: atomic ONE_SHOT consume-before-launch, persistent
DEFAULT, foreign-value write refusal, verified writes with read-back; the
`0x00 -> 0x51 -> 0x56 -> 0x58` anti-bootloop FSM with rollback escalation,
USB/battery halting split and low-battery (< 3600 mV) forced shutdown; in-OS
health milestone disarm; byte-exact codec parity suites green.*

### Level 3 — Full Multi-OS (全功能多系统)

在满足 Level 2 全部条目的基础上：

- [ ] Spec 03 图形选择器：零堆分配定点 HiDPI GOP 渲染、多模态输入
      （按键/触摸）、强制外设卸载交接 —— 需在目标硬件上演示。
- [ ] 跨 ≥ 3 个操作系统实现 Spec 04 `multibootctl` CLI 与 `--json` 契约
      （Suite E 端到端证据）。
- [ ] 独立 Maintenance OS 恢复路径 + SHA-256 载荷完整性校验。

*EN: on top of Level 2: Spec 03 zero-heap fixed-point HiDPI GOP graphical
picker with multimodal input and forced peripheral detach handoff
(demonstrated on the target hardware), `multibootctl` + `--json` across at least three
OSes (Suite E evidence), a dedicated maintenance OS recovery path with
SHA-256 payload integrity checks.*

## 3. 证据测试套件 (Evidence test suites)

**中文**：以下主机套件是官方认可的一致性证据（全部由 `make test` 一键驱动，
入口 [Makefile](../Makefile)）：

| 证据 | 内容 | 级别映射 |
| --- | --- | --- |
| `make test` | 聚合入口（freestanding + C + Python） | L1 |
| [tests/c/test_core_c11.c](../tests/c/test_core_c11.c) | C11 核心编解码（bootflag/OMBCv1/guard/清单） | L1/L2 |
| [tests/c/test_picker_c11.c](../tests/c/test_picker_c11.c) | 选择器状态机：消费先于启动、守卫提交顺序、拒绝语义 | L1/L2 |
| [tests/c/test_backends.c](../tests/c/test_backends.c) | 板级后端：ESP RAM 盘往返、SDAM 单元与守卫步进 | L2 |
| [tests/test_c_parity.py](../tests/test_c_parity.py) | C ↔ Python 位精确对齐 + CLI 冒烟 | L2 |
| [tests/test_conformance_v1.py](../tests/test_conformance_v1.py) | Suite A 清单/Schema、Suite B SDAM 字节级、Suite C OMBCv1、Suite D 守卫 FSM、Suite E CLI 端到端 | L1/L2/L3 |
| `python3 tools/multiboot_validate.py <manifest>` | 清单合规 + 分级提示 | L1/L2/L3 |

Level 3 中 “硬件上演示” 的项目（GOP、多模态输入、Maintenance OS、实机
SHA-256）必须由项目方自己提供实机演示记录/日志作为补充证据，主机套件无法
替代。

**EN**: the suites above are the official host-side evidence, all driven by
`make test`. Level 3 device-only requirements need additional on-device
demonstration logs recorded by the project itself; host suites cannot
substitute them.

## 4. 徽章使用规则 (Badge usage rules)

**中文**：

1. **可复现**：徽章声明必须附带从干净检出即可重放的证据命令
   （至少 `make test` + `tools/multiboot_validate.py`），输出与声明级别一致。
2. **版本钉扎**：徽章绑定具体 OpenMultiBoot 版本（如 v0.6.0）与清单/固件
   版本号；升级后需重新自评并更新证据。
3. **就高不就低**：只有满足某级别**及其以下全部**条目并可出具证据时才能声明
   该级别；缺任何一项必须降级声明。
4. **自我认证 ≠ 审计**：徽章表示按本清单自查通过，不暗示任何第三方审计或
   法律符合性担保。
5. **隐私**：证据日志与徽章页面不得出现设备序列号、私钥内容、专有固件细节
   或绝对本地用户路径（与 CI 隐私 grep 同一标准）。
6. **单徽章制**：每个（固件, 清单, 硬件）组合声明一次徽章；不允许为同一
   组合挂多个级别徽章。

**EN**: reproducibility from a clean checkout with pinned versions; claim
only the highest level whose requirements (and all lower ones) are fully
evidenced; self-certification is not an audit; evidence logs must stay
privacy-clean (no serials, no secrets, no absolute local paths); one badge
per firmware/manifest/hardware combination.

---

*相关：[Spec 05](../spec/v1.0/05-security-and-conformance.md) ·
[INTEGRATION-GUIDE.md](./INTEGRATION-GUIDE.md) ·
[boards/generic-uefi-esp/README.md](../boards/generic-uefi-esp/README.md) ·
[boards/qualcomm-sdam-v2/README.md](../boards/qualcomm-sdam-v2/README.md)*
