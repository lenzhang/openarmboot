# OpenMultiBoot Specification 06 · Cross-OS Startup Disk Companion (启动磁盘辅助面板)

> **规范编号**: OMB-SPEC-006 · **版本**: v1.0 · **状态**: Standard Draft  
> **关键词约定**: 本文档中的 `MUST`、`MUST NOT`、`REQUIRED`、`SHOULD`、`SHOULD NOT`、`MAY` 均按 [RFC 2119](https://www.rfc-editor.org/rfc/rfc2119) 解释。

---

## 1. 概述 (Overview)

在 macOS 上，「启动磁盘 (Startup Disk)」面板让用户在当前运行的系统内直接选择下次重启进入的系统；本规范把这一交互范式标准化为**跨操作系统启动磁盘辅助面板 (Startup Disk Companion)**：

- **macOS**：原生 SwiftUI/AppKit 启动磁盘面板；
- **Linux / Ubuntu**：桌面 TUI 或 GUI 前端；
- **Windows ARM64**：设置页样式的前端（PowerShell 模块宿主驱动）。

辅助面板本身**不拥有**任何启动控制语义：它 `MUST` 完全通过 [Spec 04](04-cross-os-switcher-api.md) 定义的 `multibootctl` 契约（子命令、JSON 输出、标准退出码）读写 Boot Control 与 Health Guard。面板 `MUST NOT` 内置任何私有提权后门，也 `MUST NOT` 直接触碰底层控制存储（SDAM/nvmem、NVRAM、ESP 控制块文件）。参考 TUI 见 [tools/startup_disk_tui.py](../../tools/startup_disk_tui.py)。

设计目标（与 [Spec 01 §1](01-architecture-and-manifest.md) 的工程原则一致）：

1. **契约唯一化**：所有平台的面板共享同一 IPC 与退出码语义；
2. **权限分离**：面板进程非特权运行，写入经平台授权入口完成；
3. **双重验证**：任何写入前 `--dry-run` 预演，写入后强制读回校验（见 [Spec 02 §2](02-boot-control-and-health-guard.md)）；
4. **零第三方依赖**：参考 TUI 仅使用 Python 3.11+ 标准库。

---

## 2. 进程模型与权限分离 (Privilege Separation)

### 2.1 非特权 UI 进程

- 面板/GUI/TUI 进程 `MUST` 以**普通用户权限**运行；
- **全部**控制写入 `MUST` 经由平台授权的 `multibootctl` 入口完成，具体模式：
  - **macOS**：`launchd` + `PrivilegedHelperTool`（或等价的 `pkexec` 授权 helper）；GUI 通过 XPC 将子命令转发给已授权 helper，helper 再调用 `multibootctl`；
  - **Linux**：`polkit` (`pkexec`) 或 `sudo` 包装器（参考 [Spec 04 §4.2](04-cross-os-switcher-api.md)）；
  - **Windows ARM64**：以提升权限运行的 PowerShell 模块宿主（`SeSystemEnvironmentPrivilege`），参考 [Spec 04 §4.4](04-cross-os-switcher-api.md)。
- UI 进程 `MUST NOT` 解析或写入原始控制存储：直接 SDAM/nvmem 写入、直接 NVRAM 变量写入、直接改写 ESP `OMBCv1` 控制块文件均被禁止；内核/驱动写门禁默认关闭（见 [Spec 05](05-security-and-conformance.md)）。

### 2.2 拒绝与指引 (Denial & Guidance)

- 收到退出码 `4`（权限不足 / 写门禁未开）时，UI `MUST` 展示明确的**授权指引文本**（如 "请使用 sudo 或 polkit (pkexec) 授权后重试"），并正常结束本次操作；
- UI `MUST NOT` 自动重试、自动提权或静默循环（拒绝 → 指引 → 等待用户下一次显式发起）；
- 任何来自 `multibootctl` 的 `stderr` 文本 `SHOULD` 原样透传给最终用户，作为人类可读诊断。

### 2.3 无守护进程自动写入

所有写入 `MUST` 由用户显式发起；UI `MUST NOT` 以后台守护/定时器形式自动写入控制存储（`health-confirm` 的 systemd 单元属 OS 集成，见 [Spec 04 §4.2](04-cross-os-switcher-api.md)，不属于面板行为）。

---

## 3. JSON IPC 契约 (JSON IPC Contract)

### 3.1 进程调用与解析

UI ↔ `multibootctl` 的 IPC `MUST` 为：

```text
multibootctl --json [--backend <name>] [--state-file <path>] [--dry-run] <command> [arg]
```

- 从 `stdout` 中解析**恰好一个** JSON 对象，且其 `schema_version == 1`；
- `stderr` 为人类可读信息，`MUST NOT` 参与机器解析；
- **退出码是唯一权威信号**（进程存活、输出文本均不覆盖退出码语义）。

### 3.2 退出码 → UI 行为映射

沿用 [Spec 04 §2.3](04-cross-os-switcher-api.md) 的标准退出码，UI 侧行为映射如下：

| 退出码 | Spec 04 语义 | 面板 UI 行为 |
| --- | --- | --- |
| `0` | 操作成功（含读回校验通过） | 继续流程；仅在读回验证通过后方可展示"立即重启"入口 |
| `1` | 参数错误 / 清单校验失败 | 视为**输入缺陷**：展示用法提示，不重试 |
| `2` | 后端不可访问或 I/O 失败 | 弹出一次性 Toast/提示（后端不可达），不重试 |
| `3` | 策略拒写（外来字节、保留目标如 `once-windows`/`default-windows`、存在性复核失败） | 弹出策略拒绝对话框；**MUST NOT 自动重试**（该请求在当前策略下永远无效） |
| `4` | 权限不足 / 写门禁未开 | 展示授权指引文本（§2.2），正常退出本次操作 |
| `5` | 读回校验不匹配 | 弹出校验警报；**FORBIDDEN**：在获得一次全新的 `status` 且其 `control.effective_next` 与意图一致之前，UI `MUST NOT` 提供或自动触发重启 |

### 3.3 前向兼容与 CLI 缺陷判定

- JSON 对象中出现的**未知额外字段** `MUST` 被忽略（前向兼容）；
- 缺失 `schema_version`、或其类型不是整数 `1`、或 `stdout` 不是合法 JSON 对象 → UI `MUST` 判定为 **CLI 缺陷**（按 `1` 类输入/工具错误处理并展示诊断），`MUST NOT` 猜测语义继续写入。

### 3.4 `status --json` 输出示例

与 [Spec 04 §3.1](04-cross-os-switcher-api.md) 完全一致：

```json
{
  "schema_version": 1,
  "backend": "sdam-v2",
  "control": {
    "owned": true,
    "raw_hex": "0xe3",
    "default": "macos",
    "once": "ubuntu",
    "effective_next": "ubuntu"
  },
  "guard": {
    "owned": true,
    "raw_hex": "0x00",
    "state": "clean",
    "fail_count": 0,
    "using_rollback": false,
    "last_failed": false,
    "runtime_healthy": true
  }
}
```

`list --json` 的条目结构（`id`、`title`、`available`、`running`、`guarded`）见 [Spec 04 §3.2](04-cross-os-switcher-api.md)，面板列表视图 `MUST` 以实时存在性复核后的 `available` 为准渲染。

---

## 4. Dry-Run 与读回验证双重契约 (Dry-Run & Read-Back Double Contract)

### 4.1 强制写入序列 (Mandatory Write Sequence)

对**每一次**变更操作（`next`、`default`、`clear-next`、`reset`），UI `MUST` 依序执行：

1. **(a) 预演**：`multibootctl --dry-run --json <cmd> [arg]`；预演 `MUST` 返回退出码 `0` 方可进入真实写入；将计算出的前后状态（before/after）呈现在确认对话框中；
2. **(b) 真实写入**：`multibootctl --json <cmd> [arg]`；
3. **(c) 退出码检查**：要求退出码 `0`；非零 → 按 §3.2 映射处理并终止本次操作；
4. **(d) 全新读回**：立即执行一次全新的 `multibootctl --json status`（禁止复用写入前的缓存）；
5. **(e) 意图核对**：对 `next`/`default` 校验 `control.effective_next`（以及 `control.default`/`control.once`）与用户意图一致；不一致 → 警报 + 禁止重启（§3.2 退出码 `5` 的 UI 侧等价物）。

### 4.2 重启授权 (Reboot Affordance)

- `multibootctl` 的 `--reboot` 选项 `MUST NOT` 被辅助面板使用；面板 `MUST` 在**读回验证通过之后**才展示自己独立的"立即重启 (restart now)"入口，并调用**操作系统原生重启路径**（如 macOS `/sbin/shutdown -r now`、Linux `systemctl reboot`、Windows 原生重启 API）；
- 写入成功但重启调用失败时，界面 `MUST` 明确告知"启动项已保存，请手动重启"（与 [Spec 04 §4.1](04-cross-os-switcher-api.md) 一致）。

### 4.3 序列化与用户发起

- **同一时刻仅允许一个操作**：UI `MUST NOT` 并行发起多个控制写入；
- 全部操作为用户显式发起（无后台自动写入，见 §2.3）。

---

## 5. 各平台 UI 集成指南 (Per-Platform UI Integration Guide)

### 5.1 macOS / Darwin — 启动磁盘面板

- SwiftUI/AppKit 面板展示已探测的可用系统磁贴，明确标注当前运行系统；提供"仅下次重启 (ONCE)"与"设为默认 (DEFAULT)"两种模式；
- **只读 ESP 探测**：通过 Disk Arbitration 以只读方式挂载/扫描 ESP 获取清单与载荷存在性（平台驱动提供只读 ESP 桥接时直接读取）；提交重启前 `MUST` 对目标做一次实时存在性复核；
- **二次确认**：仅当用户在确认弹窗点击提交后方可触发写入流程（§4.1）；当设置持久默认且已存在挂起 `ONCE` 时，弹窗 `MUST` 明确提示"**一次性切换将在下次重启优先执行**"（镜像 [Spec 04 §4.1](04-cross-os-switcher-api.md)）；
- 权限路径见 §2.1（PrivilegedHelperTool / pkexec-equivalent）。

### 5.2 Linux / Ubuntu — TUI/GUI

- 桌面前端 `SHOULD` 复用参考实现 [tools/startup_disk_tui.py](../../tools/startup_disk_tui.py)（零依赖，支持交互与 `--non-interactive` 脚本模式）；
- 非特权调用遇退出码 `4` 时给出 `sudo`/`polkit (pkexec)` 指引后正常退出（§2.2）；
- **systemd 健康确认集成**：启用防死循环守卫的发行版 `SHOULD` 部署 `multiboot-health-confirm.service`（模板见 [Spec 04 §4.2](04-cross-os-switcher-api.md)）；面板仅做只读 `guard-status` 展示，不代替该服务。

### 5.3 Windows ARM64 — 设置页前端

- `uefi-nvram` 后端平台：通过 PowerShell 模块 `OpenMultiBoot` 驱动 `multibootctl`（或等价 Win32 固件环境变量 API），前端运行于提升权限的模块宿主中（§2.1）；
- `sdam-v2` 单字节后端平台：Windows 启动由图形选择器磁贴直接链式加载 `bootmgfw.efi`（镜像 [Spec 04 §4.4](04-cross-os-switcher-api.md)），Windows 内无 SDAM 编码位可写；从 Windows 切回其他系统经选择器或（固件同时支持时）`uefi-nvram` 后端完成。

### 5.4 Maintenance OS — 不适用

Maintenance OS 为纯内存离线维护环境（见 [Spec 04 §4.5](04-cross-os-switcher-api.md)），无常驻桌面前端；其修复能力（离线重置控制存储等）由自身工具链承担，本规范的面板契约不约束它。

---

## 6. 参考实现与一致性要求 (Reference Implementation & Conformance)

### 6.1 参考 TUI

[tools/startup_disk_tui.py](../../tools/startup_disk_tui.py) 为零依赖（Python 3.11+ 标准库）参考面板：

- 纯 stdin/stdout 行式交互菜单（无 curses）；
- `--non-interactive` 脚本模式：命令按行从 stdin 读入，结果以**紧凑 JSON 行**输出，供 CI 机器校验；
- `--allow-reboot` 仅在交互模式且用户显式确认后打印 OS 原生重启提示；本参考实现**不**自行执行任何关机/重启子进程，`--non-interactive` 模式永不重启；
- 定位 CLI：`--multibootctl` 参数 > 环境变量 `MULTIBOOTCTL` > `./build/multibootctl` > `PATH` 中的 `multibootctl`。

### 6.2 一致性检查清单 (Companion Conformance Checklist)

任何辅助面板实现（含 GUI）`MUST` 满足以下各项，方可声明符合本规范：

1. UI 进程以非特权运行，不直接读写原始控制存储（§2.1）；
2. 所有控制写入仅通过 `multibootctl` 授权入口完成（§2.1）；
3. 每次 `--json` 调用的 `stdout` 解析恰好一个 JSON 对象且校验 `schema_version == 1`（§3.1、§3.3）；
4. 以退出码为唯一权威信号，并按 §3.2 表映射 UI 行为；
5. 退出码 `3` 呈现策略拒绝对话框且不自动重试（§3.2）；
6. 退出码 `4` 呈现授权指引文本且不自动提权、不自动重试（§2.2）；
7. 每次变更前先 `--dry-run --json` 预演并要求其退出码 `0`，确认框展示 before/after（§4.1）；
8. 每次变更成功后立即执行全新 `status --json` 读回并核对意图（§4.1）；
9. 读回不匹配时呈现警报，且在重新验证通过前禁止提供/触发重启（§3.2 退出码 `5`）；
10. 不使用 `multibootctl --reboot`；重启入口仅在读回通过后出现并走 OS 原生路径（§4.2）；
11. 同一时刻仅一个操作在途，无并行写入（§4.3）；
12. 无后台守护自动写入，全部操作由用户发起（§2.3）；
13. 设置持久默认且存在挂起 `ONCE` 时，明确提示一次性切换优先生效（§5.1）；
14. 忽略未知 JSON 字段并保持前向兼容（§3.3）。

### 6.3 参考 TUI 自身退出码

TUI 对 `multibootctl` 退出码 `0..5` **原样透传**（pass-through），并附加：

| TUI 退出码 | 语义 |
| --- | --- |
| `0` | 会话全部成功 |
| `1` | 用法/输入错误，或 CLI `stdout` JSON 解析失败（视为 CLI 缺陷） |
| `2` | 后端 I/O 错误（透传自 ctl） |
| `3` | 策略拒写（透传自 ctl） |
| `4` | 权限/写门禁拒绝（透传自 ctl，附授权指引） |
| `5` | 读回校验不匹配（UI 侧警报，附"重启被禁止"警告） |

---

## 7. 会话与写入序列示例 (Appendix: Worked Examples)

### 7.1 一次 `next ubuntu` 的完整双重契约序列

以 `esp-file` 后端为例，面板内部 `MUST` 走完如下五步（对应 §4.1）：

```text
$ multibootctl --dry-run --json --backend esp-file --state-file <P> next ubuntu
  -> exit 0, control.once: none -> ubuntu（在确认框中展示 before/after）
$ multibootctl --json --backend esp-file --state-file <P> next ubuntu
  -> exit 0
$ multibootctl --json --backend esp-file --state-file <P> status        # 全新读回
  -> exit 0, control.effective_next == "ubuntu"  => 意图一致，放行
```

若第 4 步读回的 `effective_next` 不是 `ubuntu`（例如仍为 `macos`），面板 `MUST` 立即弹出校验警报并以退出码 `5` 结束本次操作：

```text
!! 读回校验不匹配 (read-back verification mismatch): expected "ubuntu", observed "macos"
!! 在获得一次全新且一致的 `status` 之前，MUST NOT 提供或触发重启 (reboot forbidden)。
```

### 7.2 `--non-interactive` 机器可读输出

参考 TUI 脚本模式对每行输入命令输出一条紧凑 JSON（单行，便于测试断言）：

```json
{"op": "status", "ok": true, "exit_code": 0, "effective_next": "macos"}
{"op": "next", "ok": true, "exit_code": 0, "target": "ubuntu", "effective_next": "ubuntu"}
{"op": "quit", "ok": true, "exit_code": 0}
```

约定：

- `ok == (exit_code == 0)`；
- 变更类操作（`next`/`default`/`clear-next`/`reset`）附带读回后的 `effective_next` 与意图 `target`；
- `status`/`list` 附带完整 ctl JSON 负载（未知字段原样保留）；
- 会话整体退出码为**首个失败操作的退出码**（无失败时为 `0`；空 stdin → `0`）。

### 7.3 挂起 ONCE 下的 `default` 语义

当存在挂起 `ONCE`（如 `once == "ubuntu"`）时执行 `default macos`：

- 写入保留 `ONCE`，读回校验的期望值为：`control.default == "macos"` 且 `control.effective_next == "ubuntu"`（`ONCE` 优先，见 [Spec 04 §2.2](04-cross-os-switcher-api.md)）；
- 面板确认框 `MUST` 同步提示"一次性切换将在下次重启优先执行"（§5.1）。
