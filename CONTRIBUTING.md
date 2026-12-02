# 贡献指南 (Contributing to OpenMultiBoot)

[简体中文](#简体中文) | [English](#english)

感谢为 OpenMultiBoot 多系统引导规范与参考实现做出贡献。本文件为贡献约定的单一权威来源，中英双语对齐；机器可校验的门禁定义见 [`.github/workflows/ci.yml`](.github/workflows/ci.yml) 与 [`docs/EXTRACTION-PLAN.md`](docs/EXTRACTION-PLAN.md) 第 4 节。

## 简体中文

### 开发环境搭建

- 工具链：任意支持 C11 的 `cc`（clang / gcc）+ Python 3.11+（仅标准库，零第三方依赖）；macOS SwiftUI 辅助面板需要 macOS + SwiftPM。
- 构建与全量一致性测试：

```bash
make test                                        # 独立 C11 零 libc 检查 + ASan/UBSan C 套件 + Python 套件
python3 -m unittest discover -s tests -v         # 单独运行 Python 一致性套件
make e2e                                         # 端到端生命周期套件（tests/e2e/test_e2e_lifecycle.py）
scripts/package-release.sh                       # 组装发布产物暂存目录 + tarball + SHA256SUMS
scripts/package-release.sh --check               # 解包校验发布产物
```

- macOS SwiftUI 辅助面板（`apps/macos-startup-disk/`，详见其 [`README.md`](apps/macos-startup-disk/README.md)）：

```bash
cd apps/macos-startup-disk && swift build && swift test
```

### 提交规范

本仓库遵循 Conventional Commits 风格（既有历史示例见 `git log`）：

- `feat(v0.6.0): add de-branded EDK II OpenMultiBootPkg, ...`
- `feat(v0.3.0): add freestanding C11 core headers/library, ...`
- `feat: establish OpenMultiBoot v1.0 specification suite, ...`

约定：`feat` / `fix` / `docs` / `test` / `chore` 前缀；跨阶段大版本交付使用 `feat(v<版本号>):` 形式并在正文说明安全不变量与交付边界；标题祈使句、不超过 72 列；正文用空行与标题分隔。

### DCO 签名

所有提交须携带 DCO（Developer Certificate of Origin 1.1）签名：`git commit -s`，尾部追加 `Signed-off-by: 名字 <邮箱>`；请使用可持续联系到你的真实邮箱。

### 编码标准

- **C**：统一 `CFLAGS_COMMON = -std=c11 -Wall -Wextra -Werror -pedantic -Iinclude`（见 [`Makefile`](Makefile)），零警告零容忍；核心库与 picker 库必须保持**纯独立（freestanding）零 libc**——由 `make test-freestanding` 的 `nm -u` 未定义符号检查强制，禁止 `malloc`/堆分配与浮点指令（`-mgeneral-regs-only`、无隐式浮点）。
- **每个源码文件头部必须携带 `SPDX-License-Identifier`**：代码与工具为 `BSD-2-Clause-Patent`，`spec/`、`docs/` 文档为 `CC-BY-4.0`，边界不得污染。
- **Python**：3.11+、仅标准库、零第三方依赖；工具输出保持 `--json` 契约稳定（[Spec 04](spec/v1.0/04-cross-os-switcher-api.md)）。
- **Swift**：SwiftPM 工程；仅通过 `multibootctl --json` 与引导控制交互，不直接触碰后端存储。

### 隐私规则（CI 全仓库审计，零容忍）

提交与仓库文件中**禁止**出现：

- 个人主目录绝对路径前缀（形如 `/Users` 后接路径分隔符）与挂载卷前缀（形如 `/Volumes` 后接路径分隔符）；
- 名为 `private` 的目录前缀（`private` 后接路径分隔符）；
- 登录钥匙串 secret 字符串（`login` 与 `secret` 之间以点号相连的形式）；
- 真实设备序列号、Wi-Fi 凭证/密钥、第三方专有固件与受版权保护的品牌图标。

### PR 检查清单

- [ ] `make test` 全绿（含 picker 主机测试与独立 C11 零 libc 检查）
- [ ] 触及生命周期/后端行为时 `make e2e` 全绿
- [ ] `python3 -m unittest discover -s tests -v` 全绿
- [ ] `python3 tools/multiboot_validate.py examples/multiboot-arm64-tablet.toml examples/multiboot-minimal.toml` 语义等价校验通过
- [ ] 新增/修改的 Markdown 相对链接全部可解析（CI 链接审计）
- [ ] 隐私审计通过（无任何个人绝对路径、序列号、凭证）
- [ ] 每个新增源码文件携带 SPDX 头
- [ ] `CHANGELOG.md` 条目已更新，全部提交带 DCO 签名

## English

### Development setup

- Toolchain: any C11-capable `cc` (clang / gcc) + Python 3.11+ (standard library only, zero third-party dependencies); the macOS SwiftUI companion requires macOS + SwiftPM.
- Build and full conformance run:

```bash
make test                                        # freestanding C11 zero-libc check + ASan/UBSan C suites + Python suites
python3 -m unittest discover -s tests -v         # Python conformance suites alone
make e2e                                         # end-to-end lifecycle suite (tests/e2e/test_e2e_lifecycle.py)
scripts/package-release.sh                       # stage release tree + tarball + SHA256SUMS
scripts/package-release.sh --check               # unpack and verify the packaged release
```

- macOS SwiftUI companion (`apps/macos-startup-disk/`, see its [`README.md`](apps/macos-startup-disk/README.md)):

```bash
cd apps/macos-startup-disk && swift build && swift test
```

### Commit style

This repository follows Conventional Commits (see `git log` for history): prefixes `feat` / `fix` / `docs` / `test` / `chore`; cross-phase deliverables use the `feat(v<version>):` form and describe safety invariants and delivery boundaries in the body; imperative subject lines, no longer than 72 columns, body separated from the subject by a blank line.

### DCO / sign-off

Every commit must carry a Developer Certificate of Origin (1.1) sign-off: `git commit -s` appends a `Signed-off-by: Name <email>` trailer; please use an email that stays reachable.

### Coding standards

- **C**: the shared `CFLAGS_COMMON = -std=c11 -Wall -Wextra -Werror -pedantic -Iinclude` (see [`Makefile`](Makefile)) is zero-warning, zero-tolerance; the core and picker libraries must remain **freestanding and zero-libc**, enforced by the `nm -u` undefined-symbol gate in `make test-freestanding`; no `malloc`/heap allocation and no floating-point instructions (`-mgeneral-regs-only`, no implicit float).
- **Every source file must start with an `SPDX-License-Identifier`**: `BSD-2-Clause-Patent` for code and tools, `CC-BY-4.0` for `spec/` and `docs/`; the boundary must stay unpolluted.
- **Python**: 3.11+, standard library only, zero third-party dependencies; keep the `--json` output contract stable ([Spec 04](spec/v1.0/04-cross-os-switcher-api.md)).
- **Swift**: SwiftPM projects; talk to boot control only through `multibootctl --json`, never touch backend storage directly.

### Privacy rules (CI audits every tracked file, zero tolerance)

Commits and repository files must contain **no**: personal home-directory absolute path prefixes (a `/Users`-style prefix followed by a path separator) or mounted-volume prefixes (a `/Volumes`-style prefix followed by a path separator); no `private`-directory prefixes (`private` followed by a path separator); no login-keychain secret strings (`login` and `secret` joined by a dot); no real device serial numbers, Wi-Fi credentials/keys, proprietary third-party firmware, or copyrighted brand icons.

### PR checklist

- [ ] `make test` fully green (incl. picker host tests and the freestanding zero-libc check)
- [ ] `make e2e` green when lifecycle/backend behavior is touched
- [ ] `python3 -m unittest discover -s tests -v` fully green
- [ ] `python3 tools/multiboot_validate.py examples/multiboot-arm64-tablet.toml examples/multiboot-minimal.toml` validation passes
- [ ] All new/modified relative Markdown links resolve (CI link audit)
- [ ] Privacy audit passes (no personal absolute paths, serials, or credentials)
- [ ] Every new source file carries an SPDX header
- [ ] `CHANGELOG.md` entry added and all commits DCO-signed
