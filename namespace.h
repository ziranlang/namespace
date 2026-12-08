#ifndef ZIRAN_NAMESPACE_H
#define ZIRAN_NAMESPACE_H
#include "zx/runtime.h"

typedef struct ZxNamespace ZxNamespace;

/* The runtime owns the context. Failure returns NULL and sets errno. */
ZxNamespace *zx_namespace_prepare_root(ZxRuntime *, const char *root);
const char *zx_namespace_cwd(ZxNamespace *);
/* Returns a caller-owned read-only descriptor for a regular virtual file. */
int zx_namespace_open_file(ZxNamespace *, const char *virtual_path);
void zx_namespace_prepare(ZxRuntime *, void *platform);
#endif
