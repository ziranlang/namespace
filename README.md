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

`FileEntry.device` identifies the filesystem containing an entry when the provider supplies it. Compare these opaque strings within a session to schedule transfers. They do not identify physical disks or persist across remounts.

## C programs

`file.h` reads, writes, inspects and lists files in the same root. Run
`tests/file.c` with `ZX_NAMESPACE_ROOT` set to an empty directory to check it.

```c
#include "ziran/namespace/file.h"

size_t size;
unsigned char *bytes = ziran_file_read("/data/map.dat", &size);
```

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

## Desktop entries

The three additional entries compile into ZX. All use version 1 of the same
rooted namespace service. None require a display, file picker or shell.

```ts
import { openDirectory, tickDirectory, closeDirectory } from "ziran/namespace/directory";
import { startFileJob, stepFileJob } from "ziran/namespace/operations";

const folder = openDirectory("/", { hidden: true, sort: "name" });
while (folder.loading) tickDirectory(folder, 0);
const first = folder.entries[0];
closeDirectory(folder);
if (first && first.kind === "file") {
  const job = startFileJob([{
    action: "copy", path: `/${first.name}`, expected: first.revision,
    destination: `/${first.name}.copy`
  }]);
  while (job.status === "running") stepFileJob(job, 8);
  // Inspect job.results for each destination, conflict or error.
}
```

- **`directory`** returns the first page on open. In a view, call
  `tickDirectory(model, milliseconds)` once per frame with a monotonic clock.
  It reads at most one more page or polls a watch and returns whether the
  published state changed. `refreshDirectory` starts a fresh scan. Later pages
  replace the initial rows together in sorted order. A failed refresh preserves
  the displayed rows. Read `error` and `watchError` separately. `sortFiles`
  accepts name, size, modified or type, with optional reverse order.
  `closeDirectory` releases both cursor and watch. Do this on navigation and
  unmount. Keep one model per subscription.
- **`filesystem`** exposes `filesystem({ action: "capabilities" })`, `resolve`,
  `stat`, `list` and `next` (128 entries per page), `watch` and `poll`, plus
  individual mutations and streams. A missing cursor ends a listing. Close
  abandoned cursors, watches and readers with `close`. Use `openRead` and
  `openWrite` with `read`/`write` or direct `transfer` (64 KiB per call).
  `finish` consumes the writer and commits a new file. Closing a writer before
  finish discards its unfinished output. Failures carry `ok: false`, `error` and
  `message`. See [the typed requests and results](filesystem.ts).
- **`operations`** accepts canonical absolute non-root paths. A `FileTask`
  describes copy, move, rename, link, create, mkdir, trash, restore, delete or
  purge. `stepFileJob` runs up to 128 steps. `cancelFileJob` closes active
  resources. A cancelled or partial batch reports committed entries per task.
  Copies stage new files by default. Set `direct: true` on a copy, move or
  `openWrite` request to expose new files under their destination names as they
  grow. Closing an unfinished writer removes its file only if the same inode
  is still there. Replacements always stage. An interrupted process can leave
  an incomplete direct copy behind.
  Set `verify: true` to compare regular files with their sources before
  completing the task. Each comparison step reads up to 32 KiB per file
  and advances `verifiedBytes`. Filesystem caches may serve reads. Cancellation
  during comparison discards the unfinished file and preserves any prior target.
  Completed children stay committed. A move tries rename and streams across
  filesystems only for a cross-device result. Destinations must be unused unless a regular file copy, move or restore specifies the
  exact existing destination revision in `replace`. Copy and move jobs stage the
  incoming data first. All three preserve the prior file in Trash at commit and include
  its restoration in undo. The final rename still requires an unused name.
  `reverseFileJob` creates a new job for reversible completed tasks in reverse
  order, including a revision check. Delete and purge are permanent. Callers
  must obtain confirmation before invoking them.

Use `FileEntry.name` as returned when joining paths. Literal backslashes are
escaped as `\\` and control or invalid UTF-8 bytes as `\xHH`. An entry's `id`
identifies the underlying device and inode. Hard links can share this ID.
`revision` additionally includes change time and size. An `expected` revision
rejects an intervening change. Directory traversal never follows symlinks.
Copying a symlink copies its target text.
`size` counts regular file bytes or the symbolic link's own length. On Linux,
`allocatedSize` gives bytes allocated on disk when known, including zero for
an unallocated sparse file. The provider uses the existing no-follow `statx`
or `stat` result and Linux's 512-byte block units, without an extra filesystem
lookup or library. Other hosts may omit this field.

The explicit `linkTarget` request returns a resolved virtual `path` and `entry`.
Absolute links start at the namespace root. Resolution rejects paths above the
root and chains longer than 40 links. It leaves mutation and traversal unchanged.

On Linux, a `restore` task or filesystem request accepts an optional `destination`.
The provider checks the original Trash record and uses the existing rooted path
resolver and no-overwrite rename. The destination must be outside Trash. The
result and undo history use the actual restored path. Omitting the destination
restores the recorded location. Replacement jobs require an explicit destination,
the source revision in `expected` and the destination revision in `replace`.

Set `emptyOnly` on parent `mkdir` jobs to retain any folders containing new files during undo.

Linux supports inotify and Trash. With the system root, the provider uses
`$XDG_DATA_HOME/Trash` (by default `~/.local/share/Trash`) with
[Trash metadata](https://specifications.freedesktop.org/trash/latest/).
A restricted root keeps its own `.Trash-<uid>` inside that namespace.
A failed move to Trash leaves the original in place, including on a different
filesystem. `trashPath` gives the files directory. `trashInfo` resolves the
original path. Direct restore requests refuse to replace another entry. Purge removes the
matching metadata after removing the item. Browser mounts support the paged
model and byte streams. Watches and Trash report unsupported there.

### Changing permissions

`filesystem({ action: "chmod", path, mode, expected: entry.revision })` sets the nine ordinary access bits on a readable file or directory. Pass an integer from 0 through 511. The reply includes the updated entry. Obtain the revision from a fresh listing or `stat`. The provider rejects links, special files and entries with special mode bits. This changes only the selected object. A mode that removes read access can prevent reopening it through the provider.

Explorer and other document managers share this request. The existing BSD-3-Clause namespace provider (baseline `328caa7`) already supplies rooted descriptor traversal, identity checks and POSIX `fchmod` for copy metadata. This reuses those facilities without copying third-party code or resetting modification times. The same provider is compiled for Emscripten. Run `tests/permissions.ts` with an empty private namespace.

On Linux, entries include `owner` and `group` when the corresponding numeric IDs resolve in the first 256 local user and group records (names under 128 bytes). The namespace caches that snapshot for its lifetime to avoid remote name service lookups during enumeration. Keep displaying the numeric ID when a name is absent. `filesystem({ action: "groups" })` lists the effective and supplementary groups as `{ gid, name? }` records. `chgrp` accepts `path`, numeric `gid` and the full `expected` revision for a regular file or directory. The same operation in a file job records the previous group for Undo. The OS checks membership and access on both changes. Restoring a previous group requires permission to assign that group.

`Directory.hiddenCount` counts dot-prefixed names in the published listing, including those omitted by the hidden-file filter. Refreshing publishes the count and entries together.
