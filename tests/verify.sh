#!/bin/sh
set -eu
export ZX_NAMESPACE_ROOT=$(mktemp -d)
trap 'python3 -c "import shutil,os; shutil.rmtree(os.environ[\"ZX_NAMESPACE_ROOT\"])"' EXIT
mkdir "$ZX_NAMESPACE_ROOT/tree"
printf old > "$ZX_NAMESPACE_ROOT/old"
printf abc > "$ZX_NAMESPACE_ROOT/source"
: > "$ZX_NAMESPACE_ROOT/tree/empty"
head -c 148763 /dev/urandom > "$ZX_NAMESPACE_ROOT/tree/payload"
ziran/ziran/ziran run ziran/ziran/modules/namespace/tests/verify.ts
cmp "$ZX_NAMESPACE_ROOT/tree/payload" "$ZX_NAMESPACE_ROOT/result/payload"
test -f "$ZX_NAMESPACE_ROOT/result/empty"
test "$(cat "$ZX_NAMESPACE_ROOT/old")" = old
test ! -e "$ZX_NAMESPACE_ROOT/bad"
test -z "$(find "$ZX_NAMESPACE_ROOT" -name '.zx-transfer-*' -print -quit)"
cmp "$ZX_NAMESPACE_ROOT/tree/payload" "$ZX_NAMESPACE_ROOT/direct/payload"
test -f "$ZX_NAMESPACE_ROOT/direct/empty"
test ! -s "$ZX_NAMESPACE_ROOT/visible"
