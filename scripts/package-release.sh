#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
#
# OpenArmBoot release packaging (v1.0.0-rc1).
#
# Usage:
#   scripts/package-release.sh          Build artifacts, stage dist/openarmboot-<version>/,
#                                       create dist/openarmboot-<version>-<os>-<arch>.tar.gz,
#                                       and write dist/SHA256SUMS.
#   scripts/package-release.sh --check  Verify an existing tarball: recorded SHA-256,
#                                       extraction, key-file checks, VERSION consistency.
#
# No sudo, no network. Repo-root-relative: the script resolves its own
# location and operates from the repository root.
set -euo pipefail
shopt -s nullglob

# Avoid macOS AppleDouble (._*) side files in copies and tarballs.
export COPYFILE_DISABLE=1

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

fail() {
    printf 'package-release: FAIL %s\n' "$*" >&2
    exit 1
}

if [ ! -f VERSION ]; then
    fail "VERSION file missing"
fi
VERSION="$(head -n 1 VERSION | tr -d '[:space:]')"
if [ -z "$VERSION" ]; then
    fail "VERSION file is empty"
fi

case "$(uname -s)" in
    Darwin) OS="macos" ;;
    Linux)  OS="linux" ;;
    *) fail "unsupported system: $(uname -s)" ;;
esac

ARCH="$(uname -m)"
case "$ARCH" in
    aarch64) ARCH="arm64" ;;
esac

if command -v shasum >/dev/null 2>&1; then
    sha256_tool() { shasum -a 256 "$@"; }
elif command -v sha256sum >/dev/null 2>&1; then
    sha256_tool() { sha256sum "$@"; }
else
    fail "no sha256 tool found (shasum or sha256sum)"
fi

STAGE_DIR="dist/openarmboot-$VERSION"
TARBALL="dist/openarmboot-$VERSION-$OS-$ARCH.tar.gz"
SUMS="dist/SHA256SUMS"

# ---------------------------------------------------------------------------
# --check mode: verify an existing tarball without rebuilding anything.
# ---------------------------------------------------------------------------
if [ "${1:-}" = "--check" ]; then
    [ -f "$TARBALL" ] || fail "tarball not found: $TARBALL (run package-release.sh first)"
    [ -f "$SUMS" ]    || fail "SHA256SUMS not found: $SUMS"

    recorded="$(awk 'NR==1 {print $1}' "$SUMS")"
    actual="$(sha256_tool "$TARBALL" | awk '{print $1}')"
    [ "$recorded" = "$actual" ] || fail "SHA-256 mismatch: recorded=$recorded actual=$actual"

    tmpdir="$(mktemp -d)"
    trap 'rm -rf "$tmpdir"' EXIT
    tar -xzf "$TARBALL" -C "$tmpdir"
    root="$tmpdir/openarmboot-$VERSION"

    test -f "$root/bin/armbootctl" || fail "bin/armbootctl missing"
    test -x "$root/bin/armbootctl" || fail "bin/armbootctl not executable"
    test -f "$root/lib/libopenarmboot.a" || fail "lib/libopenarmboot.a missing"
    for h in bootflag bootguard oabc_v1 manifest; do
        test -f "$root/include/openarmboot/$h.h" || fail "include/openarmboot/$h.h missing"
    done
    test -f "$root/spec/v1.0/06-startup-disk-api.md" || fail "spec/v1.0/06-startup-disk-api.md missing"
    test -f "$root/schema/armboot.v1.schema.json"  || fail "schema/armboot.v1.schema.json missing"
    test -f "$root/Makefile" || fail "Makefile missing"
    test -f "$root/LICENSE"  || fail "LICENSE missing"
    staged_version="$(head -n 1 "$root/VERSION" | tr -d '[:space:]')"
    [ "$staged_version" = "$VERSION" ] || fail "VERSION content mismatch inside tarball"

    printf 'package-release: PASS %s %s\n' "$TARBALL" "$actual"
    exit 0
fi

if [ "${1:-}" != "" ]; then
    fail "unknown mode: $1 (expected --check or no argument)"
fi

# ---------------------------------------------------------------------------
# Build mode
# ---------------------------------------------------------------------------
make clean
make lib cli

test -f build/armbootctl       || fail "build/armbootctl not produced"
test -f build/libopenarmboot.a || fail "build/libopenarmboot.a not produced"

rm -rf "$STAGE_DIR"
mkdir -p "$STAGE_DIR/bin" "$STAGE_DIR/lib" "$STAGE_DIR/include/openarmboot"
cp build/armbootctl       "$STAGE_DIR/bin/armbootctl"
cp build/libopenarmboot.a "$STAGE_DIR/lib/libopenarmboot.a"
cp include/openarmboot/*.h "$STAGE_DIR/include/openarmboot/"

cp -R spec   "$STAGE_DIR/spec"
cp -R schema "$STAGE_DIR/schema"

mkdir -p "$STAGE_DIR/tools"
for py in tools/*.py; do
    cp "$py" "$STAGE_DIR/tools/"
done

cp -R examples "$STAGE_DIR/examples"

# docs: Markdown files only.
mkdir -p "$STAGE_DIR/docs"
find docs -name '*.md' -type f | while IFS= read -r md; do
    mkdir -p "$STAGE_DIR/$(dirname "$md")"
    cp "$md" "$STAGE_DIR/$md"
done

# Board BSP kit and macOS companion app are delivered by parallel work
# packages; include them when present, note when not.
if [ -d boards ]; then
    cp -R boards "$STAGE_DIR/boards"
else
    printf 'package-release: note: boards/ not present yet (parallel work package), skipped\n' >&2
fi

if [ -d apps/macos-startup-disk ]; then
    mkdir -p "$STAGE_DIR/apps"
    cp -R apps/macos-startup-disk "$STAGE_DIR/apps/macos-startup-disk"
    # Sources only: strip build artifacts.
    find "$STAGE_DIR/apps/macos-startup-disk" -type d \
        \( -name '.build' -o -name 'build' -o -name 'DerivedData' -o -name '*.xcresult' \) \
        -prune -exec rm -rf {} +
    rm -rf "$STAGE_DIR/apps/macos-startup-disk"/*.xcodeproj
    rm -rf "$STAGE_DIR/apps/macos-startup-disk"/*.xcworkspace
else
    printf 'package-release: note: apps/macos-startup-disk not present yet (parallel work package), skipped\n' >&2
fi

# Top-level governance & build files.
for f in README.md README.en.md LICENSE VERSION CHANGELOG.md CHANGELOG.en.md Makefile; do
    test -f "$f" || fail "top-level file missing: $f"
    cp "$f" "$STAGE_DIR/"
done

tar -czf "$TARBALL" -C dist "openarmboot-$VERSION"
( cd dist && sha256_tool "$(basename "$TARBALL")" > "SHA256SUMS" )

printf 'package-release: staged %s\n' "$STAGE_DIR"
printf 'package-release: tarball %s (%s bytes)\n' "$TARBALL" "$(wc -c < "$TARBALL" | tr -d '[:space:]')"
printf 'package-release: sha256 %s\n' "$(awk 'NR==1 {print $1}' "$SUMS")"
printf 'package-release: wrote %s\n' "$SUMS"
