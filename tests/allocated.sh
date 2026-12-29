#!/bin/sh
set -eu
work=$(mktemp -d "$TMPDIR/namespace-allocation.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
export ZX_NAMESPACE_ROOT="$work"
printf data > "$work/sparse"
truncate -s 16777216 "$work/sparse" "$work/hole"
ln -s sparse "$work/link"
mkdir "$work/folder"
for i in $(seq 1 130); do : > "$work/empty-$i"; done
for name in sparse hole link folder; do
  export "ZX_BLOCKS_$name=$(stat -c %b "$work/$name")"
done
ziran/ziran/ziran run ziran/ziran/modules/namespace/tests/allocated.ts
