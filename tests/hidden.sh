#!/bin/sh
set -eu
export ZX_NAMESPACE_ROOT=$(mktemp -d)
trap 'python3 -c "import shutil,os; shutil.rmtree(os.environ[\"ZX_NAMESPACE_ROOT\"])"' EXIT
mkdir "$ZX_NAMESPACE_ROOT/listing"
touch "$ZX_NAMESPACE_ROOT/listing/.hidden"
for i in $(seq 1 500); do : > "$ZX_NAMESPACE_ROOT/listing/file$i"; done
ziran/ziran/ziran run ziran/ziran/modules/namespace/tests/hidden.ts
