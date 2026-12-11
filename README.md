# Filesystem namespace

Each connected runtime owns a directory descriptor and a virtual current
working directory. POSIX embedders call `zx_namespace_prepare_root` with their
chosen root. A native Ziran application can bind `service("namespace")` and set
`ZX_NAMESPACE_ROOT` to a directory when launching. The initial virtual path
is `/`. `zx_namespace_cwd` borrows its string until the next `cd` or runtime
disposal. `zx_namespace_open_file` returns a caller-owned read-only regular
file descriptor for binary consumers such as a package image loader.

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

## Browser filesystem

The browser runs the same C filesystem provider on Emscripten. Its default
root is the runtime's `/app` directory. Set `ZIRAN_WEB_ASSETS` at build time
to populate that directory. The page can modify its own copy until the
runtime closes. These writes do not change the original assets.

An embedding page can set `window.ziranNamespaceRoot` before startup to
select an existing directory in the browser filesystem. An invalid or
missing configured directory returns `unavailable`. For a program using
`ziran/process/command`, set the root to `"."` to use the command's
IndexedDB working directory across invocations. The command host serializes
access with a Web Lock. Directory entries are limited to 255 UTF-8 bytes.
