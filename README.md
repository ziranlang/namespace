# Tao filesystem namespace

Each connected ZX runtime owns a directory descriptor and a virtual current
working directory. POSIX embedders call `zx_namespace_prepare_root` with their
chosen root. A native Tao application can bind `service("namespace")` and set
`ZX_NAMESPACE_ROOT` to a directory when launching. The initial virtual path
is `/`. `zx_namespace_cwd` borrows its string until the next `cd` or runtime
disposal. `zx_namespace_open_file` returns a caller-owned read-only regular
file descriptor for binary consumers such as a ZX image loader.

The typed `namespaceRequest` function exposes `pwd`, `cd`, `list`, `read`,
`write`, `mkdir` and `remove`. Absolute paths start at the configured root.
Relative paths start at the current virtual directory. A `..` at the root
stays at the root. Directory listings contain up to 4096 entries in byte order.
File reads and writes are limited to 1 MiB of UTF-8. Write replaces the file
unless `append` is set. Replacement stages a sibling file before rename.
Namespace writers take an advisory directory lock to serialize mutations.
Removal accepts regular files and empty directories.

Directory traversal opens each component with `O_NOFOLLOW`. Symlinks can
appear as `other` in a listing and cannot be followed. The configured root
and its mount and hard-link contents remain under the embedding user's
control. See [the source review](audit/README.md) for the threat boundary.
