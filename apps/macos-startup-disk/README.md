# OpenMultiBoot macOS 启动磁盘辅助面板（Startup Disk Companion）

[简体中文](#简体中文) | [English](#english)

## 简体中文

OpenMultiBoot Spec 06 的去品牌化 macOS 参考面板：SwiftUI 前端 + 类型化 Swift 客户端，**完全**通过 Spec 04 `multibootctl --json` 子进程契约驱动启动控制（权限分离），零第三方依赖（Swift Package Manager，macOS 14+）。

### 组成

| 目标 | 说明 |
| --- | --- |
| `OpenMultiBootClient`（库） | 类型化 JSON 模型 + `MultibootController`：`status` / `next`（一次性）/ `default`（持久）/ `clear-next` / `reset` / `guard-step`；Spec 04 §2.3 退出码 1..5 到类型化错误的一一映射；每次写入遵循 Spec 06 双重契约（`--dry-run` 预检必须先退出 0 → 真实写入 → 全新 `status` 读回校验 `control.effective_next`）；从不重启、从不关机（仅返回 OS 原生重启提示）。 |
| `OpenMultiBootApp`（可执行） | SwiftUI 启动磁盘面板：OS 列表（默认 / 下次启动徽章）、一次性 vs 持久默认切换、未纳管 OS（Windows / Android）选择时的防变砖安全确认、Dry-Run 预览表单（展示精确 argv 与预检 JSON）。 |

### 构建与测试

```bash
# 先在仓库根目录构建 CLI（测试夹具）
make cli

# 构建 + 运行 25 项往返测试（针对真实 build/multibootctl 二进制与临时 OMBCv1 状态文件）
cd apps/macos-startup-disk
swift build
swift test
```

CLI 定位顺序：环境变量 `MULTIBOOTCTL` → 仓库相对 `build/multibootctl`（由 `#filePath` 推算）→ `PATH` 查找。找不到时测试以 XCTSkip 跳过。

## English

The de-branded macOS reference panel for OpenMultiBoot Spec 06: a SwiftUI front-end plus a typed Swift client that drives boot control **exclusively** through the Spec 04 `multibootctl --json` subprocess contract (privilege separation), with zero third-party dependencies (Swift Package Manager, macOS 14+).

- **OpenMultiBootClient** (library): typed JSON models + `MultibootController` for `status` / `next` (one-shot) / `default` (persistent) / `clear-next` / `reset` / `guard-step`; 1:1 mapping of Spec 04 §2.3 exit codes 1..5 to typed errors; every write follows the Spec 06 double contract (a `--dry-run` preflight must exit 0 first, then the real write, then a fresh `status` read-back verifying `control.effective_next`); never reboots or shuts down (returns an OS-native restart hint only).
- **OpenMultiBootApp** (executable): the Startup Disk panel — OS list with default / next-boot badges, a one-shot vs persistent-default toggle, an anti-bootloop safety confirmation when selecting an unguarded OS (Windows / Android), and a Dry-Run preview sheet showing the exact argv and preflight JSON.

Build and test:

```bash
make cli                          # repo root: build the CLI test fixture
cd apps/macos-startup-disk
swift build
swift test                        # 25 round-trip tests against the real binary
```

CLI resolution order: `MULTIBOOTCTL` env var → repo-relative `build/multibootctl` (derived from `#filePath`) → `PATH`. Tests XCTSkip when no binary is found.

License: BSD-2-Clause-Patent (see the top-level [`LICENSE`](../../LICENSE)).
