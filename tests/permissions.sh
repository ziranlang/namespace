#!/bin/sh
set -eu
work=$(mktemp -d)
trap 'python3 -c "import shutil,sys; shutil.rmtree(sys.argv[1])" "$work"' EXIT
export ZX_NAMESPACE_ROOT="$work"
mkdir -p "$work/tree/child"
touch "$work/tree/child/.file" "$work/outside"
chmod 700 "$work/tree" "$work/tree/child"
chmod 600 "$work/tree/child/.file" "$work/outside"
ln -s ../../outside "$work/tree/child/link"
ziran/ziran/ziran run ziran/ziran/modules/namespace/tests/permissions.ts
test "$(stat -c %a "$work/outside")" = 600
