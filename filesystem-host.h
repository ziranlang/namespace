/* Filesystem operations share the namespace's directory descriptors. A request
 * borrows ZX values only until it returns. Resources outlive individual calls. */
#include <stdint.h>
#include <time.h>
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
#include <grp.h>
#include <pwd.h>
#include <sys/inotify.h>
#include <sys/sysmacros.h>
#include <sys/syscall.h>
#endif

enum { FS_PAGE = 128, FS_CHUNK = 65536, FS_RAW = 1048576 };

typedef enum { FS_LIST, FS_WATCH, FS_READ, FS_WRITE } FsKind;

typedef struct FsResource {
  struct FsResource *next;
  unsigned id;
  FsKind kind;
  int fd, parent;
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
  int watch_id;
  unsigned watch_events;
#endif
  DIR *dir;
  struct stat initial;
  unsigned verifying_source;
  off_t verified;
  char temporary[80];
  char *name;
  const char *writing_path;
} FsResource;

/* A different process can rename a sibling while a transfer is suspended.
 * Only publish or discard the inode reserved by this writer. */
static int fs_still_staged(FsResource *item) {
  struct stat current;
  return item->writing_path &&
         !fstatat(item->parent, item->writing_path, &current, AT_SYMLINK_NOFOLLOW) &&
         current.st_dev == item->initial.st_dev &&
         current.st_ino == item->initial.st_ino;
}

static void fs_release(ZxNamespace *space, FsResource *item) {
  FsResource **link = &space->resources;
  while (*link != item) {
    link = &(*link)->next;
  }
  *link = item->next;
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
  if (item->kind == FS_WATCH && item->fd >= 0) {
    int shared = 0, duplicate = 0;
    for (FsResource *peer = space->resources; peer; peer = peer->next) {
      if (peer->kind != FS_WATCH) {
        continue;
      }
      shared = 1;
      if (peer->watch_id == item->watch_id) {
        duplicate = 1;
      }
    }
    if (shared) {
      if (!duplicate) {
        inotify_rm_watch(item->fd, item->watch_id);
      }
      item->fd = -1;
    }
  }
#endif
  if (item->dir) {
    closedir(item->dir);
  } else if (item->fd >= 0) {
    close(item->fd);
  }
  if (item->parent >= 0) {
    if (fs_still_staged(item)) {
      unlinkat(item->parent, item->writing_path, 0);
    }
    close(item->parent);
  }
  free(item->name);
  free(item);
}

static FsResource *fs_resource(ZxNamespace *space, FsKind kind, int fd) {
  FsResource *item = calloc(1, sizeof(*item));
  if (!item || space->serial == UINT32_MAX) {
    free(item);
    if (fd >= 0) {
      close(fd);
    }
    errno = ENOMEM;
    return NULL;
  }
  item->id = ++space->serial;
  item->kind = kind;
  item->fd = fd;
  item->parent = -1;
  item->next = space->resources;
  space->resources = item;
  return item;
}

static FsResource *fs_find(ZxNamespace *space, ZxValue id) {
  if (id.type == ZX_NUMBER) {
    for (FsResource *it = space->resources; it; it = it->next) {
      if (id.number == it->id) {
        return it;
      }
    }
  }
  return NULL;
}

static void fs_set(ZxRuntime *r, ZxValue object, const char *key, ZxValue value) {
  zx_set(r, object, zx_utf8(r, key), value);
}

static ZxValue fs_reply(ZxRuntime *r) {
  ZxValue value = zx_object(r, NULL, NULL, 0);
  fs_set(r, value, "ok", zx_boolean(1));
  return value;
}

static int fs_path(ZxRuntime *r, ZxNamespace *space, ZxValue text, char *path) {
  char raw[PATH_LIMIT];
  int error = fs_decode(r, text, raw);
  if (!error && !normalized(space, raw, path)) {
    return errno;
  }
  return error;
}

static void fs_identity(const struct stat *st, char id[64]) {
  snprintf(id, 64, "%llu:%llu", (unsigned long long)st->st_dev,
           (unsigned long long)st->st_ino);
}

static void fs_revision(const struct stat *st, char revision[128]) {
  snprintf(revision, 128, "%llu:%llu:%lld:%ld:%lld", (unsigned long long)st->st_dev,
           (unsigned long long)st->st_ino, (long long)st->st_ctim.tv_sec,
           (long)st->st_ctim.tv_nsec, (long long)st->st_size);
}

static int fs_matches(ZxRuntime *r, ZxValue object, const struct stat *st) {
  ZxValue expected = field(r, object, "expected");
  if (expected.type == ZX_VOID) {
    return 1;
  }
  char id[128];
  fs_identity(st, id);
  if (expected.type == ZX_STRING && expected.heap->length > strlen(id)) {
    fs_revision(st, id);
  }
  if (expected.type != ZX_STRING || expected.heap->length != strlen(id)) {
    return 0;
  }
  for (size_t i = 0; id[i]; i++) {
    if (expected.heap->text[i] != (unsigned char)id[i]) {
      return 0;
    }
  }
  return 1;
}

/* Read birth time in the same lookup as identity and revision. Do not
 * substitute ctime on filesystems that omit STATX_BTIME. */
static int fs_entry_stat(int fd, const char *name, struct stat *st, int64_t *created) {
  *created = INT64_MIN;
#if defined(__linux__) && defined(SYS_statx) && defined(STATX_BTIME) &&                \
    defined(AT_EMPTY_PATH) && !defined(__EMSCRIPTEN__)
  struct statx sx;
  if (!syscall(SYS_statx, fd, name, AT_SYMLINK_NOFOLLOW | AT_EMPTY_PATH,
               STATX_BASIC_STATS | STATX_BTIME, &sx)) {
    memset(st, 0, sizeof *st);
    st->st_dev = makedev(sx.stx_dev_major, sx.stx_dev_minor);
    st->st_ino = sx.stx_ino;
    st->st_mode = sx.stx_mode;
    st->st_size = sx.stx_size;
    st->st_blocks = (sx.stx_mask & STATX_BLOCKS) && sx.stx_blocks <= INT64_MAX
                        ? (int64_t)sx.stx_blocks
                        : -1;
    st->st_uid = sx.stx_uid;
    st->st_gid = sx.stx_gid;
    st->st_nlink = sx.stx_nlink;
    st->st_atim.tv_sec = sx.stx_atime.tv_sec;
    st->st_mtim.tv_sec = sx.stx_mtime.tv_sec;
    st->st_ctim.tv_sec = sx.stx_ctime.tv_sec;
    st->st_ctim.tv_nsec = sx.stx_ctime.tv_nsec;
    if (sx.stx_mask & STATX_BTIME) {
      *created = sx.stx_btime.tv_sec;
    }
    return 0;
  }
  if (errno != ENOSYS && errno != EINVAL && errno != EPERM) {
    return -1;
  }
#endif
  return *name ? fstatat(fd, name, st, AT_SYMLINK_NOFOLLOW) : fstat(fd, st);
}

#if defined(__linux__) && !defined(__EMSCRIPTEN__)
/* Keep directory reads independent of remote name services. Only return names for
 * IDs on visible objects or in the current process's own group list. */
static void fs_read_identities(ZxNamespace *space) {
  if (space->identities_read) {
    return;
  }
  space->identities_read = 1;
  FILE *stream = fopen("/etc/passwd", "re");
  if (stream) {
    struct passwd *account;
    while (space->user_count < 256 && (account = fgetpwent(stream))) {
      LocalIdentity *item = &space->users[space->user_count];
      if (strlen(account->pw_name) < sizeof(item->name)) {
        item->id = account->pw_uid;
        strcpy(item->name, account->pw_name);
        space->user_count++;
      }
    }
    fclose(stream);
  }
  stream = fopen("/etc/group", "re");
  if (stream) {
    struct group *group;
    while (space->group_count < 256 && (group = fgetgrent(stream))) {
      LocalIdentity *item = &space->groups[space->group_count];
      if (strlen(group->gr_name) < sizeof(item->name)) {
        item->id = group->gr_gid;
        strcpy(item->name, group->gr_name);
        space->group_count++;
      }
    }
    fclose(stream);
  }
}

static void fs_name(ZxRuntime *r, ZxValue entry, const char *key, unsigned id,
                    const LocalIdentity *items, unsigned count) {
  for (unsigned i = 0; i < count; i++) {
    if (items[i].id == id) {
      fs_set(r, entry, key, fs_display(r, items[i].name));
      return;
    }
  }
}

static ZxValue fs_groups(ZxRuntime *r, ZxNamespace *space) {
  int count = getgroups(0, NULL);
  if (count < 0) {
    return system_error(r, errno);
  }
  gid_t *ids = calloc((size_t)count + 1, sizeof(gid_t));
  if (!ids) {
    return system_error(r, ENOMEM);
  }
  if (count) {
    count = getgroups(count, ids + 1);
  }
  if (count < 0) {
    int issue = errno;
    free(ids);
    return system_error(r, issue);
  }
  ids[0] = getegid();
  fs_read_identities(space);
  ZxValue list = zx_array(r, NULL, 0);
  for (int i = 0; i <= count; i++) {
    if (i && ids[i] == ids[0]) {
      continue;
    }
    ZxValue group = zx_object(r, NULL, NULL, 0);
    fs_set(r, group, "gid", zx_number(ids[i]));
    fs_name(r, group, "name", ids[i], space->groups, space->group_count);
    zx_array_push(r, list, group);
  }
  free(ids);
  return outcome(r, "groups", list);
}
#endif

static ZxValue fs_entry(ZxRuntime *r, ZxNamespace *space, const char *name,
                        const struct stat *st, int64_t created) {
  ZxValue entry = zx_object(r, NULL, NULL, 0);
  char id[64];
  fs_identity(st, id);
  fs_set(r, entry, "name", fs_display(r, name));
  fs_set(r, entry, "id", zx_utf8(r, id));
  char device[32];
  snprintf(device, sizeof(device), "%llu", (unsigned long long)st->st_dev);
  fs_set(r, entry, "device", zx_utf8(r, device));
  char revision[128];
  fs_revision(st, revision);
  fs_set(r, entry, "revision", zx_utf8(r, revision));
  fs_set(r, entry, "kind",
         zx_utf8(r, S_ISDIR(st->st_mode)   ? "directory"
                    : S_ISREG(st->st_mode) ? "file"
                                           : "other"));
  fs_set(r, entry, "link", zx_boolean(S_ISLNK(st->st_mode)));
  fs_set(r, entry, "size",
         zx_number(S_ISREG(st->st_mode) || S_ISLNK(st->st_mode) ? (double)st->st_size
                                                                : 0));
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
  // Linux reports allocated space in 512-byte units, including for sparse files.
  if (st->st_blocks >= 0 && st->st_blocks <= 9007199254740991LL / 512) {
    fs_set(r, entry, "allocatedSize", zx_number((double)st->st_blocks * 512));
  }
  fs_read_identities(space);
  fs_name(r, entry, "owner", st->st_uid, space->users, space->user_count);
  fs_name(r, entry, "group", st->st_gid, space->groups, space->group_count);
#else
  (void)space;
#endif
  fs_set(r, entry, "uid", zx_number((double)st->st_uid));
  fs_set(r, entry, "gid", zx_number((double)st->st_gid));
  fs_set(r, entry, "links", zx_number((double)st->st_nlink));
  fs_set(r, entry, "accessed", zx_number((double)st->st_atime));
  if (created != INT64_MIN) {
    fs_set(r, entry, "created", zx_number((double)created));
  }
  fs_set(r, entry, "changed", zx_number((double)st->st_ctime));
  fs_set(r, entry, "modified", zx_number((double)st->st_mtime));
  fs_set(r, entry, "mode", zx_number(st->st_mode & 0777));
  return entry;
}

static ZxValue fs_page(ZxRuntime *r, ZxNamespace *space, FsResource *it) {
  ZxValue entries = zx_array(r, NULL, 0);
  int error = 0;
  unsigned count = 0;
  while (count < FS_PAGE) {
    errno = 0;
    struct dirent *dent = readdir(it->dir);
    if (!dent) {
      error = errno;
      break;
    }
    if (!strcmp(dent->d_name, ".") || !strcmp(dent->d_name, "..")) {
      continue;
    }
    struct stat st;
    int64_t created;
    if (fs_entry_stat(it->fd, dent->d_name, &st, &created) < 0) {
      if (errno == ENOENT) {
        continue;
      }
      error = errno;
      break;
    }
    int staging = 0;
    for (FsResource *resource = space->resources; resource; resource = resource->next) {
      if (resource->kind == FS_WRITE && resource->initial.st_dev == st.st_dev &&
          resource->initial.st_ino == st.st_ino &&
          !strcmp(resource->temporary, dent->d_name)) {
        staging = 1;
        break;
      }
    }
    if (staging) {
      continue;
    }
    ZxValue entry = fs_entry(r, space, dent->d_name, &st, created);
    zx_array_push(r, entries, entry);
    count++;
  }
  unsigned cursor = it->id;
  if (error || count < FS_PAGE) {
    fs_release(space, it);
    cursor = 0;
  }
  if (error) {
    return system_error(r, error);
  }
  ZxValue reply = fs_reply(r);
  fs_set(r, reply, "entries", entries);
  fs_set(r, reply, "cursor", zx_number(cursor));
  return namespace_wire(r, reply);
}

static int fs_rename(int from, const char *name, int to, const char *dest) {
#if defined(__linux__) && defined(SYS_renameat2) && !defined(__EMSCRIPTEN__)
  return syscall(SYS_renameat2, from, name, to, dest, 1U /* RENAME_NOREPLACE */);
#elif defined(__EMSCRIPTEN__)
  /* No other guest can mutate this synchronous mount during a request. */
  struct stat st;
  if (!fstatat(to, dest, &st, AT_SYMLINK_NOFOLLOW)) {
    errno = EEXIST;
    return -1;
  }
  if (errno != ENOENT) {
    return -1;
  }
  return renameat(from, name, to, dest);
#else
  (void)from;
  (void)name;
  (void)to;
  (void)dest;
  errno = ENOTSUP;
  return -1;
#endif
}

static ZxValue fs_watch(ZxRuntime *r, ZxNamespace *space, int fd) {
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
  /* A namespace has one event queue. Each handle consumes its own flags,
   * including when two panes watch the same inode. */
  int watcher = -1;
  for (FsResource *peer = space->resources; peer; peer = peer->next) {
    if (peer->kind == FS_WATCH) {
      watcher = peer->fd;
      break;
    }
  }
  int fresh = watcher < 0;
  if (fresh) {
    watcher = inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
  }
  if (watcher < 0) {
    if (errno == EMFILE || errno == ENFILE) {
      return failure(r, "busy", "Linux file notification limit reached");
    }
    return system_error(r, errno);
  }
  char path[64];
  snprintf(path, sizeof path, "/proc/self/fd/%d", fd);
  unsigned mask = IN_CREATE | IN_ATTRIB | IN_CLOSE_WRITE | IN_DELETE | IN_MOVED_FROM |
                  IN_MOVED_TO | IN_MOVE_SELF | IN_DELETE_SELF;
  FsResource *it = fs_resource(space, FS_WATCH, -1);
  if (!it) {
    int error = errno;
    if (fresh) {
      close(watcher);
    }
    return system_error(r, error);
  }
  it->watch_id = inotify_add_watch(watcher, path, mask);
  if (it->watch_id < 0) {
    int error = errno;
    fs_release(space, it);
    if (fresh) {
      close(watcher);
    }
    if (error == ENOSPC) {
      return failure(r, "busy", "Linux folder watch limit reached");
    }
    return system_error(r, error);
  }
  it->fd = watcher;
  return outcome(r, "handle", zx_number(it->id));
#else
  (void)space;
  (void)fd;
  return system_error(r, ENOTSUP);
#endif
}

static ZxValue fs_stream(ZxRuntime *r, ZxNamespace *space, int parent_fd,
                         const char *name, ZxValue req, int writing) {
  int fd;
  char temporary[80] = {0};
  const char *output = temporary;
  if (writing) {
    struct stat st;
    /* A replacement may stage beside a matching file. Finish still never
     * overwrites it, even when another writer races the final rename. */
    if (!fstatat(parent_fd, name, &st, AT_SYMLINK_NOFOLLOW)) {
      if (field(r, req, "expected").type != ZX_STRING || !S_ISREG(st.st_mode)) {
        return system_error(r, EEXIST);
      }
      if (!fs_matches(r, req, &st)) {
        return system_error(r, ESTALE);
      }
    } else if (errno != ENOENT || field(r, req, "expected").type != ZX_VOID) {
      return system_error(r, errno);
    }
    ZxValue direct = field(r, req, "direct");
    if (direct.type == ZX_BOOLEAN && direct.number &&
        field(r, req, "expected").type == ZX_VOID) {
      output = name;
    } else {
      snprintf(temporary, sizeof temporary, ".zx-transfer-%ld-%u", (long)getpid(),
               ++space->temporary);
    }
    fd = openat(parent_fd, output, O_RDWR | O_EXCL | O_CREAT | O_CLOEXEC, 0600);
  } else {
    fd = regular(parent_fd, name, O_RDONLY);
  }
  if (fd < 0) {
    return system_error(r, errno);
  }
  FsResource *it = fs_resource(space, writing ? FS_WRITE : FS_READ, fd);
  if (!it) {
    if (writing) {
      unlinkat(parent_fd, output, 0);
    }
    return system_error(r, ENOMEM);
  }
  int error = 0;
  if (writing) {
    it->parent = fcntl(parent_fd, F_DUPFD_CLOEXEC, 0);
    if (it->parent < 0) {
      error = errno;
      unlinkat(parent_fd, output, 0);
    } else {
      if (fstat(fd, &it->initial)) {
        error = errno;
        unlinkat(parent_fd, output, 0);
      }
      strcpy(it->temporary, temporary);
      it->name = strdup(name);
      if (!it->name) {
        if (!error) {
          unlinkat(parent_fd, output, 0);
        }
        error = ENOMEM;
      } else if (!error) {
        it->writing_path = temporary[0] ? it->temporary : it->name;
      }
    }
  } else if (fstat(fd, &it->initial)) {
    error = errno;
  } else if (!fs_matches(r, req, &it->initial)) {
    error = ESTALE;
  }
  if (error) {
    fs_release(space, it);
    return system_error(r, error);
  }
  return outcome(r, "handle", zx_number(it->id));
}

static int fs_source_changed(FsResource *it) {
  struct stat now;
  if (fstat(it->fd, &now) < 0) {
    return errno;
  }
  struct stat *before = &it->initial;
  if (now.st_size != before->st_size || now.st_mtim.tv_sec != before->st_mtim.tv_sec ||
      now.st_mtim.tv_nsec != before->st_mtim.tv_nsec ||
      now.st_ctim.tv_sec != before->st_ctim.tv_sec ||
      now.st_ctim.tv_nsec != before->st_ctim.tv_nsec) {
    return ESTALE;
  }
  return 0;
}

/* Use the existing transfer buffer for both halves of a bounded comparison.
 * Positional reads leave the transfer cursors untouched. */
static ZxValue fs_verify(ZxRuntime *r, FsResource *reader, FsResource *writer,
                         unsigned char *data) {
  if (!writer || writer->kind != FS_WRITE ||
      (writer->verifying_source && writer->verifying_source != reader->id)) {
    return system_error(r, EINVAL);
  }
  if (!writer->verifying_source) {
    if (sync_file(writer->fd) || fstat(writer->fd, &writer->initial)) {
      return system_error(r, errno);
    }
    writer->verifying_source = reader->id;
  }
  if (writer->initial.st_size != reader->initial.st_size) {
    return failure(r, "verification", "Copied file size differs from the source");
  }
  off_t left = reader->initial.st_size - writer->verified;
  size_t count = left > FS_CHUNK / 2 ? FS_CHUNK / 2 : (size_t)left;
  for (int side = 0; side < 2; ++side) {
    int fd = side ? writer->fd : reader->fd;
    size_t done = 0;
    while (done < count) {
      ssize_t n = pread(fd, data + side * count + done, count - done,
                        writer->verified + (off_t)done);
      if (n < 0 && errno == EINTR) {
        continue;
      }
      if (n <= 0) {
        return system_error(r, n ? errno : EIO);
      }
      done += (size_t)n;
    }
  }
  if (memcmp(data, data + count, count)) {
    return failure(r, "verification", "Copied file contents differ from the source");
  }
  writer->verified += (off_t)count;
  return outcome(r, "count", zx_number(count));
}

static ZxValue fs_finish(ZxRuntime *r, ZxNamespace *space, FsResource *writer,
                         FsResource *reader) {
  int error = 0;
  struct stat output;
  if (writer->verifying_source) {
    error = !reader || writer->verifying_source != reader->id ||
                    writer->verified != writer->initial.st_size
                ? EINVAL
                : fs_source_changed(writer);
  }
  if (!error && reader) {
    error = fs_source_changed(reader);
    struct stat *source = &reader->initial;
    if (!error && fstat(writer->fd, &output)) {
      error = errno;
    }
    if (!error && output.st_size != source->st_size) {
      error = EIO;
    }
    if (!error && fchmod(writer->fd, source->st_mode & 0777)) {
      error = errno;
    }
#ifndef __EMSCRIPTEN__
    struct timespec times[] = {source->st_atim, source->st_mtim};
    if (!error && futimens(writer->fd, times)) {
      error = errno;
    }
#endif
  }
  if (!error && sync_file(writer->fd)) {
    error = errno;
  }
  if (!error && fstat(writer->fd, &output)) {
    error = errno;
  }
  if (!error && !fs_still_staged(writer)) {
    error = ESTALE;
  }
  if (close(writer->fd) && !error) {
    error = errno;
  }
  writer->fd = -1;
  if (!error && writer->temporary[0] &&
      fs_rename(writer->parent, writer->temporary, writer->parent, writer->name)) {
    error = errno;
  }
  if (!error) {
    writer->writing_path = NULL;
  }
  fs_release(space, writer);
  if (error) {
    return system_error(r, error);
  }
  char id[64];
  fs_identity(&output, id);
  return outcome(r, "id", zx_utf8(r, id));
}

static ZxValue fs_poll(ZxRuntime *r, ZxNamespace *space, FsResource *it) {
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
  for (int i = 0; i < 8; i++) {
    union {
      struct inotify_event alignment;
      char bytes[8192];
    } buffer;

    ssize_t n = read(it->fd, buffer.bytes, sizeof buffer.bytes);
    if (n < 0 && errno == EINTR) {
      continue;
    }
    if (n < 0 && errno == EAGAIN) {
      break;
    }
    if (n < 0) {
      return system_error(r, errno);
    }
    if (!n) {
      break;
    }
    for (size_t at = 0; at < (size_t)n;) {
      const struct inotify_event *event =
          (const struct inotify_event *)(buffer.bytes + at);
      for (FsResource *peer = space->resources; peer; peer = peer->next) {
        if (peer->kind == FS_WATCH &&
            (peer->watch_id == event->wd || (event->mask & IN_Q_OVERFLOW))) {
          peer->watch_events |= event->mask;
        }
      }
      at += sizeof(*event) + event->len;
    }
  }
  ZxValue result = fs_reply(r);
  unsigned events = it->watch_events;
  it->watch_events = 0;
  int overflow = (events & IN_Q_OVERFLOW) != 0;
  int detached =
      (events & (IN_IGNORED | IN_MOVE_SELF | IN_DELETE_SELF | IN_UNMOUNT)) != 0;
  fs_set(r, result, "changed", zx_boolean(events != 0));
  fs_set(r, result, "overflow", zx_boolean(overflow));
  fs_set(r, result, "detached", zx_boolean(detached));
  return namespace_wire(r, result);
#else
  (void)it;
  (void)space;
  return system_error(r, ENOTSUP);
#endif
}

static ZxValue fs_handle(ZxRuntime *r, ZxNamespace *space, ZxValue req,
                         const char *action, FsResource *it) {
  if (!it) {
    return failure(r, "closed", "The handle is closed or invalid");
  }
  if (!strcmp(action, "close")) {
    fs_release(space, it);
    return outcome(r, NULL, zx_void());
  }
  if (it->kind == FS_LIST && !strcmp(action, "next")) {
    return fs_page(r, space, it);
  }
  if (it->kind == FS_WATCH && !strcmp(action, "poll")) {
    return fs_poll(r, space, it);
  }
  if (it->kind == FS_WRITE && !strcmp(action, "finish")) {
    ZxValue source = field(r, req, "source");
    FsResource *reader = fs_find(space, source);
    if (source.type != ZX_VOID && (!reader || reader->kind != FS_READ)) {
      return system_error(r, EINVAL);
    }
    return fs_finish(r, space, it, reader);
  }
  /* A raw read answers with one byte string, a marker and then the bytes.
   * Every other reply is JSON text and starts with a brace. */
  if (it->kind == FS_READ && !strcmp(action, "readRaw")) {
    ZxValue limit = field(r, req, "limit");
    if (limit.type != ZX_NUMBER || !(limit.number >= 1 && limit.number <= FS_RAW) ||
        limit.number != (unsigned)limit.number) {
      return system_error(r, EINVAL);
    }
    char *raw = malloc((size_t)limit.number + 1);
    if (!raw) {
      return system_error(r, ENOMEM);
    }
    ssize_t n;
    do {
      n = read(it->fd, raw + 1, (size_t)limit.number);
    } while (n < 0 && errno == EINTR);
    if (n < 0) {
      int error = errno;
      free(raw);
      return system_error(r, error);
    }
    raw[0] = 'b';
    ZxValue bytes = zx_byte_string(r, raw, (size_t)n + 1);
    free(raw);
    return bytes;
  }
  /* Keep the chunk off the Wasm interpreter stack. The synchronous request
   * owns this buffer until control returns to the caller. */
  if (!space->transfer) {
    space->transfer = malloc(FS_CHUNK);
  }
  if (!space->transfer) {
    return system_error(r, ENOMEM);
  }
  unsigned char *data = space->transfer;
  if (it->kind == FS_READ && !strcmp(action, "verify")) {
    return fs_verify(r, it, fs_find(space, field(r, req, "target")), data);
  }
  if (it->kind == FS_WRITE && !strcmp(action, "write")) {
    if (it->verifying_source) {
      return system_error(r, EINVAL);
    }
    ZxValue bytes = field(r, req, "bytes");
    if (bytes.type != ZX_ARRAY || bytes.heap->length > FS_CHUNK) {
      return system_error(r, EINVAL);
    }
    for (size_t i = 0; i < bytes.heap->length; i++) {
      ZxValue v = bytes.heap->items[i];
      if (v.type != ZX_NUMBER || !(v.number >= 0 && v.number <= 255) ||
          v.number != (unsigned)v.number) {
        return system_error(r, EINVAL);
      }
      data[i] = (unsigned char)v.number;
    }
    if (write_all(it->fd, (const char *)data, bytes.heap->length)) {
      return system_error(r, errno);
    }
    return outcome(r, "count", zx_number(bytes.heap->length));
  }
  int pump = !strcmp(action, "transfer");
  if (it->kind == FS_READ && (pump || !strcmp(action, "read"))) {
    FsResource *dest = fs_find(space, field(r, req, "target"));
    if (pump && (!dest || dest->kind != FS_WRITE || dest->verifying_source)) {
      return system_error(r, EINVAL);
    }
    size_t size = FS_CHUNK;
    ZxValue limit = field(r, req, "limit");
    if (limit.type != ZX_VOID) {
      if (limit.type != ZX_NUMBER || !(limit.number >= 1 && limit.number <= FS_CHUNK) ||
          limit.number != (unsigned)limit.number) {
        return system_error(r, EINVAL);
      }
      size = (size_t)limit.number;
    }
    ssize_t n;
    do {
      n = read(it->fd, data, size);
    } while (n < 0 && errno == EINTR);
    if (n < 0) {
      return system_error(r, errno);
    }
    if (pump) {
      if (write_all(dest->fd, (char *)data, (size_t)n)) {
        return system_error(r, errno);
      }
      return outcome(r, "count", zx_number(n));
    }
    ZxValue bytes = zx_array(r, NULL, 0);
    for (ssize_t i = 0; i < n; i++) {
      ZxValue value = zx_number(data[i]);
      zx_array_push(r, bytes, value);
    }
    return outcome(r, "bytes", bytes);
  }
  return system_error(r, EINVAL);
}

#include "trash-host.h"

/* Resolve only on explicit request. Expand text inside the virtual root,
 * never give the host kernel a link to follow. In particular, interpret ..
 * after expanding the preceding component, not before. */
static ZxValue fs_link_target(ZxRuntime *r, ZxNamespace *space, const char *path,
                              int fd, const char *name) {
  char resolved[PATH_LIMIT], pending[PATH_LIMIT], target[PATH_LIMIT];
  size_t used = (size_t)(name - path) - 1;
  memcpy(resolved, path, used);
  resolved[used] = 0;
  ssize_t n = readlinkat(fd, name, pending, sizeof pending);
  if (n < 0) {
    return system_error(r, errno);
  }
  if ((size_t)n >= sizeof pending) {
    return system_error(r, ENAMETOOLONG);
  }
  pending[n] = 0;
  int links = 1;
  if (pending[0] == '/') {
    used = 0;
  }
  int64_t created;
  struct stat st;
  for (;;) {
    const char *part = pending;
    while (*part == '/') {
      part++;
    }
    if (!*part) {
      if (!used) {
        strcpy(resolved, "/");
      } else {
        resolved[used] = 0;
      }
      int folder = directory(space, resolved);
      if (folder < 0) {
        return system_error(r, errno);
      }
      int error = fs_entry_stat(folder, "", &st, &created) ? errno : 0;
      close(folder);
      if (error) {
        return system_error(r, error);
      }
      break;
    }
    size_t length = strcspn(part, "/");
    const char *tail = part + length;
    if ((length == 1 && *part == '.') || (length == 2 && !memcmp(part, "..", 2))) {
      if (length == 2) {
        if (!used) {
          return system_error(r, EPERM);
        }
        while (used && resolved[--used] != '/') {
        }
      }
      memmove(pending, tail, strlen(tail) + 1);
      continue;
    }
    if (used + 1 + length >= sizeof resolved) {
      return system_error(r, ENAMETOOLONG);
    }
    resolved[used] = '/';
    memcpy(resolved + used + 1, part, length);
    resolved[used + 1 + length] = 0;
    const char *leaf;
    int dir = parent(space, resolved, &leaf);
    if (dir < 0) {
      return system_error(r, errno);
    }
    int error = 0;
    if (fs_entry_stat(dir, leaf, &st, &created)) {
      error = errno;
    } else if (S_ISLNK(st.st_mode)) {
      if (++links > 40) {
        error = ELOOP;
      } else {
        n = readlinkat(dir, leaf, target, sizeof target);
        if (n < 0) {
          error = errno;
        } else if ((size_t)n + strlen(tail) >= sizeof pending) {
          error = ENAMETOOLONG;
        } else {
          memmove(pending + n, tail, strlen(tail) + 1);
          memcpy(pending, target, n);
          if (target[0] == '/') {
            used = 0;
          }
        }
      }
    } else if (*tail && !S_ISDIR(st.st_mode)) {
      error = ENOTDIR;
    }
    close(dir);
    if (error) {
      return system_error(r, error);
    }
    if (S_ISLNK(st.st_mode)) {
      continue;
    }
    if (!*tail) {
      break;
    }
    used += 1 + length;
    memmove(pending, tail, strlen(tail) + 1);
  }
  ZxValue reply = fs_reply(r);
  fs_set(r, reply, "path", fs_display(r, resolved));
  fs_set(r, reply, "entry",
         fs_entry(r, space, !strcmp(resolved, "/") ? "/" : strrchr(resolved, '/') + 1,
                  &st, created));
  return namespace_wire(r, reply);
}

static ZxValue fs_at(ZxRuntime *r, ZxNamespace *space, ZxValue req, const char *action,
                     char *path, int fd, const char *name) {
  if (!strcmp(action, "forget")) {
    return fs_trash(r, space, req, action, path, fd, name);
  }
  if (!strcmp(action, "openRead") || !strcmp(action, "openWrite")) {
    return fs_stream(r, space, fd, name, req, !strcmp(action, "openWrite"));
  }
  struct stat st;
  int error = 0;
  if (!strcmp(action, "mkdir")) {
    if (mkdirat(fd, name, 0700)) {
      return system_error(r, errno);
    }
  } else if (!strcmp(action, "create")) {
    int file = openat(fd, name, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (file < 0) {
      return system_error(r, errno);
    }
    close(file);
  }
  int64_t created;
  if (fs_entry_stat(fd, name, &st, &created)) {
    return system_error(r, errno);
  }
  if (!fs_matches(r, req, &st)) {
    return system_error(r, ESTALE);
  }
  if (!strcmp(action, "linkTarget")) {
    return fs_link_target(r, space, path, fd, name);
  }
  if (!strcmp(action, "checkDestination")) {
    char to[PATH_LIMIT];
    const char *dest;
    error = fs_path(r, space, field(r, req, "destination"), to);
    if (error) {
      return system_error(r, error);
    }
    size_t n = strlen(path);
    if (!strncmp(path, to, n) && (!to[n] || to[n] == '/')) {
      return failure(r, "invalid-destination", "Cannot copy a folder into itself");
    }
    int target = parent(space, to, &dest);
    if (target < 0) {
      return system_error(r, errno);
    }
    struct stat existing;
    if (!fstatat(target, dest, &existing, AT_SYMLINK_NOFOLLOW)) {
      error = EEXIST;
    } else if (errno != ENOENT) {
      error = errno;
    }
    close(target);
    return error ? system_error(r, error) : outcome(r, NULL, zx_void());
  }
  int group = !strcmp(action, "chgrp");
  if (!strcmp(action, "chmod") || group) {
    ZxValue mode = field(r, req, group ? "gid" : "mode");
    if (mode.type != ZX_NUMBER ||
        !(mode.number >= 0 && mode.number <= (group ? UINT32_MAX - 1 : 0777)) ||
        mode.number != (uint32_t)mode.number ||
        field(r, req, "expected").type != ZX_STRING) {
      return system_error(r, EINVAL);
    }
    if (!S_ISDIR(st.st_mode) && !S_ISREG(st.st_mode)) {
      return system_error(r, ENOTSUP);
    }
    if (group) {
      char revision[128];
      fs_revision(&st, revision);
      if (field(r, req, "expected").heap->length != strlen(revision)) {
        return system_error(r, ESTALE);
      }
    }
    // Recheck the opened object. Never change a link target or special bits.
    int target = S_ISDIR(st.st_mode)
                     ? openat(fd, name, O_DIRECTORY | O_RDONLY | O_NOFOLLOW | O_CLOEXEC)
                     : regular(fd, name, O_RDONLY);
    if (target < 0) {
      return system_error(r, errno);
    }
    if (fstat(target, &st)) {
      error = errno;
    } else if (!fs_matches(r, req, &st)) {
      error = ESTALE;
    } else if (st.st_mode & 07000) {
      error = ENOTSUP;
    } else if (group) {
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
      if (fchown(target, (uid_t)-1, (gid_t)mode.number) || fstat(target, &st)) {
        error = errno;
      }
#else
      error = ENOTSUP;
#endif
    } else if (fchmod(target, (mode_t)mode.number) || fstat(target, &st)) {
      error = errno;
    }
    close(target);
    return error ? system_error(r, error)
                 : outcome(r, "entry", fs_entry(r, space, name, &st, created));
  }
  if (!strcmp(action, "directoryMetadata")) {
    ZxValue mode = field(r, req, "mode"), modified = field(r, req, "modified");
    if (mode.type != ZX_NUMBER || !(mode.number >= 0 && mode.number <= 0777) ||
        modified.type != ZX_NUMBER ||
        !(modified.number >= -62135596800.0 && modified.number <= 253402300799.0)) {
      return system_error(r, EINVAL);
    }
    int folder = openat(fd, name, O_DIRECTORY | O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (folder < 0) {
      return system_error(r, errno);
    }
    if (fstat(folder, &st)) {
      error = errno;
    } else if (!fs_matches(r, req, &st)) {
      error = ESTALE;
    }
    if (!error && fchmod(folder, (mode_t)mode.number)) {
      error = errno;
    }
#ifndef __EMSCRIPTEN__
    struct timespec times[] = {st.st_atim, {.tv_sec = (time_t)modified.number}};
    if (!error && futimens(folder, times)) {
      error = errno;
    }
#endif
    close(folder);
    return error ? system_error(r, error) : outcome(r, NULL, zx_void());
  }
  if (!strcmp(action, "trash") || !strcmp(action, "restore") ||
      !strcmp(action, "trashInfo")) {
    return fs_trash(r, space, req, action, path, fd, name);
  }
  if (!strcmp(action, "text")) {
    int file = regular(fd, name, O_RDONLY);
    if (file < 0) {
      return system_error(r, errno);
    }
    ZxValue reply = read_text(r, file);
    close(file);
    return reply;
  }
  if (!strcmp(action, "stat") || !strcmp(action, "mkdir") ||
      !strcmp(action, "create")) {
    return outcome(r, "entry", fs_entry(r, space, name, &st, created));
  }
  if (!strcmp(action, "unlink")) {
    if (!S_ISREG(st.st_mode) && !S_ISDIR(st.st_mode) && !S_ISLNK(st.st_mode)) {
      return system_error(r, ENOTSUP);
    }
    if (unlinkat(fd, name, S_ISDIR(st.st_mode) ? AT_REMOVEDIR : 0)) {
      error = errno;
    }
  } else if (!strcmp(action, "rename") || !strcmp(action, "link") ||
             !strcmp(action, "copyLink")) {
    char to[PATH_LIMIT];
    const char *dest;
    error = fs_path(r, space, field(r, req, "destination"), to);
    if (error) {
      return system_error(r, error);
    }
    int target = parent(space, to, &dest);
    if (target < 0) {
      return system_error(r, errno);
    }
    if (!strcmp(action, "rename")) {
      if (fs_rename(fd, name, target, dest)) {
        error = errno;
      }
    } else if (!strcmp(action, "copyLink")) {
      char value[PATH_LIMIT];
      ssize_t n = readlinkat(fd, name, value, sizeof value);
      if (n < 0) {
        error = errno;
      } else if ((size_t)n >= sizeof value) {
        error = ENAMETOOLONG;
      } else {
        value[n] = 0;
        if (symlinkat(value, target, dest) ||
            fstatat(target, dest, &st, AT_SYMLINK_NOFOLLOW)) {
          error = errno;
        }
      }
    } else {
      /* Keep links relative to their virtual parent, even with a nested root. */
      char relative[PATH_LIMIT];
      size_t at = 0;
      for (const char *p = to + 1; *p; p++) {
        if (*p == '/') {
          if (at + 3 >= sizeof relative) {
            error = ENAMETOOLONG;
            break;
          }
          memcpy(relative + at, "../", 3);
          at += 3;
        }
      }
      if (strlen(path + 1) + at >= sizeof relative) {
        error = ENAMETOOLONG;
      }
      if (!error) {
        strcpy(relative + at, path + 1);
        if (symlinkat(relative, target, dest)) {
          error = errno;
        } else if (fstatat(target, dest, &st, AT_SYMLINK_NOFOLLOW)) {
          error = errno;
        }
      }
    }
    close(target);
  } else {
    return failure(r, "invalid-request", "Unknown filesystem action");
  }
  if (error) {
    return system_error(r, error);
  }
  char id[64];
  fs_identity(&st, id);
  return outcome(r, "id", zx_utf8(r, id));
}

static ZxValue fs_request(ZxRuntime *r, ZxNamespace *space, ZxValue req) {
  ZxValue version = field(r, req, "version");
  if (version.type != ZX_NUMBER || version.number != 1) {
    return failure(r, "unsupported", "Unsupported filesystem protocol version");
  }
  ZxValue operation = field(r, req, "action");
  if (!scalar_string(operation) || operation.heap->length > 24) {
    return system_error(r, EINVAL);
  }
  size_t length;
  char *key = zx_to_utf8_bytes(r, operation, &length);
  char action[25] = {0};
  if (length < sizeof action && !memchr(key, 0, length)) {
    memcpy(action, key, length);
  }
  free(key);
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
  if (!strcmp(action, "groups")) {
    return fs_groups(r, space);
  }
#endif
  if (!strcmp(action, "trashPath")) {
    return fs_trash(r, space, req, action, NULL, -1, NULL);
  }
  if (!strcmp(action, "capabilities")) {
    ZxValue caps = fs_reply(r);
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
    int desktop = 1;
#else
    int desktop = 0;
#endif
    fs_set(r, caps, "watch", zx_boolean(desktop));
    fs_set(r, caps, "trash", zx_boolean(desktop));
    fs_set(r, caps, "version", zx_number(1));
    fs_set(r, caps, "pageSize", zx_number(FS_PAGE));
    fs_set(r, caps, "chunkSize", zx_number(FS_CHUNK));
    return namespace_wire(r, caps);
  }
  if (field(r, req, "handle").type != ZX_VOID) {
    return fs_handle(r, space, req, action, fs_find(space, field(r, req, "handle")));
  }
  char path[PATH_LIMIT];
  int error = fs_path(r, space, field(r, req, "path"), path);
  if (error) {
    return system_error(r, error);
  }
  if (!strcmp(action, "resolve")) {
    return outcome(r, "path", fs_display(r, path));
  }
  if (!strcmp(action, "list") || !strcmp(action, "watch") ||
      (!strcmp(action, "stat") && !strcmp(path, "/"))) {
    int fd = directory(space, path);
    if (fd < 0) {
      return system_error(r, errno);
    }
    if (!strcmp(action, "list")) {
      struct stat initial;
      if (fstat(fd, &initial) || !fs_matches(r, req, &initial)) {
        close(fd);
        return system_error(r, ESTALE);
      }
      FsResource *it = fs_resource(space, FS_LIST, fd);
      if (!it) {
        return system_error(r, errno);
      }
      it->dir = fdopendir(fd);
      if (!it->dir) {
        error = errno;
        fs_release(space, it);
        return system_error(r, error);
      }
      return fs_page(r, space, it);
    }
    struct stat st;
    int64_t created;
    ZxValue reply = !strcmp(action, "watch") ? fs_watch(r, space, fd)
                    : fs_entry_stat(fd, "", &st, &created)
                        ? system_error(r, errno)
                        : outcome(r, "entry", fs_entry(r, space, "/", &st, created));
    close(fd);
    return reply;
  }
  const char *name;
  int fd = parent(space, path, &name);
  if (fd < 0) {
    return system_error(r, errno);
  }
  ZxValue reply = fs_at(r, space, req, action, path, fd, name);
  close(fd);
  return reply;
}
