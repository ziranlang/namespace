#!/bin/sh
set -eu
export ZX_NAMESPACE_ROOT=$(mktemp -d)
trap 'python3 -c "import shutil,os; shutil.rmtree(os.environ[\"ZX_NAMESPACE_ROOT\"])"' EXIT
mkdir "$ZX_NAMESPACE_ROOT/a"
strace -qq -f -o /dev/null -e inject=inotify_init1:error=EMFILE ziran/ziran/ziran run ziran/ziran/modules/namespace/tests/watch-retry.ts
