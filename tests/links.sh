#!/bin/sh
set -eu
work=$(mktemp -d)
trap 'python3 -c "import shutil,sys; shutil.rmtree(sys.argv[1])" "$work"' EXIT
export ZX_NAMESPACE_ROOT="$work"
mkdir -p "$work/dir/nested"
touch "$work/file.txt" "$work/dir/test"
ln -s ../file.txt "$work/dir/relative"
ln -s /dir/nested "$work/folder"
ln -s folder/../test "$work/chain"
ln -s . "$work/top"
ln -s loop "$work/loop"
ln -s no-file "$work/missing"
ln -s ../file.txt "$work/outside"
ln -s file.txt/ "$work/bad"
ziran/ziran/ziran run ziran/ziran/modules/namespace/tests/links.ts
