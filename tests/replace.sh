#!/bin/sh
set -eu
work=$(mktemp -d)
trap 'python3 -c "import shutil,sys; shutil.rmtree(sys.argv[1])" "$work"' EXIT
export ZX_NAMESPACE_ROOT="$work"
printf new > "$work/source"
printf old > "$work/original"
ziran/ziran/ziran run ziran/ziran/modules/namespace/tests/replace.ts
test -z "$(find "$work" -name '.zx-transfer-*' -print -quit)"
