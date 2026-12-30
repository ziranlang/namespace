#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#define _POSIX_C_SOURCE 200809L
#include "namespace.h"
#ifdef __EMSCRIPTEN__
#include "platform/web/service.h"
extern const char zx_app_root[];
extern int zx_namespace_web_memory_file(int fd);
extern char *zx_namespace_web_root(const char *app_root);
#else
#include "services.h"
#endif
#include "../json/host.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

enum {
  PATH_LIMIT = 4096,
  TEXT_LIMIT = 1024 * 1024,
  LIST_LIMIT = 4096,
  REQUEST_LIMIT = (TEXT_LIMIT + PATH_LIMIT) * 6 + 128
};

#if defined(__linux__) && !defined(__EMSCRIPTEN__)
typedef struct {
  unsigned id;
  char name[128];
} LocalIdentity;
#endif

struct ZxNamespace {
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
  LocalIdentity users[256], groups[256];
  unsigned user_count, group_count;
  int identities_read;
#endif
#ifdef __EMSCRIPTEN__
  ZxRuntime codec;
#endif
  int root;
  unsigned temporary;
  unsigned serial;
  unsigned char *transfer;
  struct FsResource *resources;
  char cwd[PATH_LIMIT];
};

typedef struct {
  char *name;
  const char *kind;
  double size;
} Entry;

static int normalized(ZxNamespace *space, const char *input, char path[PATH_LIMIT]) {
  if (!input || !*input) {
    errno = EINVAL;
    return 0;
  }
  size_t length = 1;
  path[0] = '/';
  if (input[0] != '/') {
    length = strlen(space->cwd);
    memcpy(path, space->cwd, length);
  }
  for (const char *part = input; *part;) {
    size_t count = strcspn(part, "/");
    if (count == 2 && !memcmp(part, "..", 2)) {
      while (length > 1 && path[length - 1] != '/') {
        length--;
      }
      if (length > 1) {
        length--;
      }
    } else if (count && !(count == 1 && part[0] == '.')) {
      if (length + count + 1 >= PATH_LIMIT) {
        errno = ENAMETOOLONG;
        return 0;
      }
      if (length > 1) {
        path[length++] = '/';
      }
      memcpy(path + length, part, count);
      length += count;
    }
    part += count;
    if (*part == '/') {
      part++;
    }
  }
  path[length] = 0;
#ifdef __EMSCRIPTEN__
  // Emscripten readdir reserves 256 bytes including the terminating NUL.
  for (const char *name = path + 1; *name;) {
    size_t size = strcspn(name, "/");
    if (size > 255) {
      errno = ENAMETOOLONG;
      return 0;
    }
    name += size + (name[size] == '/');
  }
#endif
  return 1;
}

static int close_after(int fd, int result) {
  int error = errno;
  close(fd);
  errno = error;
  return result;
}

static int directory(ZxNamespace *space, const char *path) {
  int fd = openat(space->root, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (fd < 0) {
    return -1;
  }
  for (const char *part = path + 1; *part;) {
    size_t count = strcspn(part, "/");
    char name[PATH_LIMIT];
    memcpy(name, part, count);
    name[count] = 0;
    int next = openat(fd, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    close_after(fd, next);
    if (next < 0) {
      return -1;
    }
    fd = next;
    part += count + (part[count] == '/');
  }
  return fd;
}

static int parent(ZxNamespace *space, char *path, const char **name) {
  char *leaf = strrchr(path, '/');
  *name = leaf + 1;
  if (!**name) {
    errno = EPERM;
    return -1;
  }
  if (leaf == path) {
    return directory(space, "/");
  }
  *leaf = 0;
  int fd = directory(space, path);
  *leaf = '/';
  return fd;
}

static int regular(int fd, const char *name, int flags) {
  struct stat state;
  if (fstatat(fd, name, &state, AT_SYMLINK_NOFOLLOW) < 0) {
    if (errno != ENOENT || !(flags & O_CREAT)) {
      return -1;
    }
  } else if (!S_ISREG(state.st_mode)) {
    errno = S_ISLNK(state.st_mode) ? ELOOP : S_ISDIR(state.st_mode) ? EISDIR : EINVAL;
    return -1;
  }
  int file = openat(fd, name, flags | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0600);
  if (file < 0) {
    return -1;
  }
  if (fstat(file, &state) || !S_ISREG(state.st_mode)) {
    errno = EINVAL;
    return close_after(file, -1);
  }
  return file;
}

const char *zx_namespace_cwd(ZxNamespace *space) {
  return space ? space->cwd : NULL;
}

int zx_namespace_open_file(ZxNamespace *space, const char *virtual_path) {
  char path[PATH_LIMIT];
  if (!space) {
    errno = ENODEV;
    return -1;
  }
  if (!normalized(space, virtual_path, path)) {
    return -1;
  }
  const char *name;
  int fd = parent(space, path, &name);
  if (fd < 0) {
    return -1;
  }
  return close_after(fd, regular(fd, name, O_RDONLY));
}

static ZxValue field(ZxRuntime *r, ZxValue object, const char *key) {
  return zx_get(r, object, zx_utf8(r, key));
}

/* Replies are raw JSON data. A value with no RFC 8259 form is a defect in
 * this provider: fail with its name instead of dropping it. */
static ZxValue namespace_wire(ZxRuntime *r, ZxValue data) {
  ZiranJsonHostResult written = ziran_json_host_write(r, data);
  if (written.error) {
    zx_error("namespace JSON data: %s", written.error);
  }
  return written.value;
}

static ZxValue outcome(ZxRuntime *r, const char *key, ZxValue value) {
  ZxValue answer = zx_object(r, NULL, NULL, 0);
  zx_set(r, answer, zx_utf8(r, "ok"), zx_boolean(1));
  if (key) {
    zx_set(r, answer, zx_utf8(r, key), value);
  }
  return namespace_wire(r, answer);
}

static ZxValue failure(ZxRuntime *r, const char *code, const char *message) {
  ZxValue keys[] = {zx_utf8(r, "ok"), zx_utf8(r, "error"), zx_utf8(r, "message")};
  ZxValue values[] = {zx_boolean(0), zx_utf8(r, code), zx_utf8(r, message)};
  return namespace_wire(r, zx_object(r, keys, values, 3));
}

static ZxValue system_error(ZxRuntime *r, int error) {
  switch (error) {
  case EXDEV:
    return failure(r, "cross-device", "Paths are on different filesystems");
  case ESTALE:
    return failure(r, "changed", "The original entry changed during this operation");
  case ENOTSUP:
    return failure(r, "unsupported", "The filesystem does not support this operation");
  case ENOENT:
    return failure(r, "not-found", "Path does not exist");
  case ENOTDIR:
    return failure(r, "not-directory", "Path component is not a directory");
  case EISDIR:
    return failure(r, "is-directory", "Path is a directory");
  case EEXIST:
    return failure(r, "exists", "Path already exists");
  case ENOTEMPTY:
    return failure(r, "not-empty", "Directory is not empty");
  case EACCES:
  case EPERM:
  case EROFS:
    return failure(r, "denied", "Operation is not allowed");
  case ELOOP:
    return failure(r, "symlink", "Symbolic links cannot be followed");
  case EAGAIN:
    return failure(r, "busy", "Directory is busy");
  case EINVAL:
    return failure(r, "invalid-path", "Path does not identify a supported file");
  case ENAMETOOLONG:
  case EFBIG:
  case EOVERFLOW:
    return failure(r, "limit", "Operation exceeds the namespace limit");
  case EILSEQ:
    return failure(r, "encoding", "File contents or name must be valid UTF-8");
  case ENODEV:
    return failure(r, "unavailable", "A namespace root is required");
  default:
    return failure(r, "io", "Filesystem operation failed");
  }
}

#include "path-codec.h"

static ZxValue utf8(ZxRuntime *r, const char *bytes, size_t size) {
  ZxValue unicode = zx_utf8_bytes(r, bytes, size);
  size_t length;
  char *roundtrip = zx_to_utf8_bytes(r, unicode, &length);
  int valid = size == length && !memcmp(bytes, roundtrip, size);
  free(roundtrip);
  return valid ? unicode : zx_void();
}

static ZxValue read_text(ZxRuntime *r, int fd) {
  char *buffer = malloc(TEXT_LIMIT + 1);
  if (!buffer) {
    return system_error(r, ENOMEM);
  }
  size_t size = 0;
  ZxValue result = zx_void();
  while (size <= TEXT_LIMIT) {
    ssize_t count = read(fd, buffer + size, TEXT_LIMIT + 1 - size);
    if (count < 0 && errno == EINTR) {
      continue;
    }
    if (count < 0) {
      result = system_error(r, errno);
      break;
    }
    if (count == 0) {
      ZxValue text = utf8(r, buffer, size);
      result =
          text.type == ZX_STRING ? outcome(r, "text", text) : system_error(r, EILSEQ);
      break;
    }
    size += (size_t)count;
  }
  free(buffer);
  return result.type == ZX_VOID ? system_error(r, EFBIG) : result;
}

static int compare_entries(const void *a, const void *b) {
  return strcmp(((const Entry *)a)->name, ((const Entry *)b)->name);
}

static ZxValue list_entries(ZxRuntime *r, int fd) {
  DIR *stream = fdopendir(fd);
  if (!stream) {
    int error = errno;
    close(fd);
    return system_error(r, error);
  }
  Entry *entries = calloc(LIST_LIMIT, sizeof(*entries));
  if (!entries) {
    closedir(stream);
    return system_error(r, ENOMEM);
  }
  size_t length = 0;
  int error = 0;
  for (;;) {
    errno = 0;
    struct dirent *item = readdir(stream);
    if (!item) {
      error = errno;
      break;
    }
    if (!strcmp(item->d_name, ".") || !strcmp(item->d_name, "..")) {
      continue;
    }
    if (length == LIST_LIMIT) {
      error = EOVERFLOW;
      break;
    }
    struct stat state;
    if (fstatat(fd, item->d_name, &state, AT_SYMLINK_NOFOLLOW) < 0) {
      if (errno == ENOENT) {
        continue;
      }
      error = errno;
      break;
    }
    char *name = strdup(item->d_name);
    if (!name) {
      error = ENOMEM;
      break;
    }
    entries[length++] =
        (Entry){.name = name,
                .kind = S_ISREG(state.st_mode)   ? "file"
                        : S_ISDIR(state.st_mode) ? "directory"
                                                 : "other",
                .size = S_ISREG(state.st_mode) ? (double)state.st_size : 0};
  }
  closedir(stream);
  qsort(entries, length, sizeof(*entries), compare_entries);
  ZxValue list = zx_array(r, NULL, 0);
  for (size_t i = 0; i < length; i++) {
    if (!error) {
      ZxValue name = utf8(r, entries[i].name, strlen(entries[i].name));
      if (name.type == ZX_VOID) {
        error = EILSEQ;
      } else {
        ZxValue keys[] = {zx_utf8(r, "name"), zx_utf8(r, "kind"), zx_utf8(r, "size")};
        ZxValue values[] = {name, zx_utf8(r, entries[i].kind),
                            zx_number(entries[i].size)};
        ZxValue entry = zx_object(r, keys, values, 3);
        zx_array_push(r, list, entry);
      }
    }
    free(entries[i].name);
  }
  free(entries);
  return error ? system_error(r, error) : outcome(r, "entries", list);
}

static int sync_file(int fd) {
#ifdef __EMSCRIPTEN__
  // MEMFS writes are synchronous. Emscripten fd_sync would suspend inside
  // the synchronous namespace callback even when there is nothing to flush.
  if (zx_namespace_web_memory_file(fd)) {
    return 0;
  }
#endif
  return fsync(fd);
}

static int write_all(int fd, const char *text, size_t length) {
  while (length) {
    ssize_t count = write(fd, text, length);
    if (count < 0 && errno == EINTR) {
      continue;
    }
    if (count <= 0) {
      if (!count) {
        errno = EIO;
      }
      return -1;
    }
    text += count;
    length -= (size_t)count;
  }
  return 0;
}

static int append_text(int parent_fd, const char *name, const char *text,
                       size_t length) {
  int fd = regular(parent_fd, name, O_WRONLY | O_APPEND | O_CREAT);
  if (fd < 0) {
    return -1;
  }
  struct stat previous;
  if (fstat(fd, &previous)) {
    return close_after(fd, -1);
  }
  if ((uint64_t)previous.st_size > TEXT_LIMIT - length) {
    errno = EFBIG;
    return close_after(fd, -1);
  }
  if (write_all(fd, text, length)) {
    int error = errno;
    if (ftruncate(fd, previous.st_size)) {
      error = EIO;
    }
    errno = error;
    return close_after(fd, -1);
  }
  return close(fd);
}

static int replace_text(ZxNamespace *space, int parent_fd, const char *name,
                        const char *text, size_t length) {
  struct stat existing;
  mode_t mode = 0600;
  if (fstatat(parent_fd, name, &existing, AT_SYMLINK_NOFOLLOW) == 0) {
    if (!S_ISREG(existing.st_mode)) {
      errno = S_ISLNK(existing.st_mode)   ? ELOOP
              : S_ISDIR(existing.st_mode) ? EISDIR
                                          : EINVAL;
      return -1;
    }
    mode = existing.st_mode & 0777;
  } else if (errno != ENOENT) {
    return -1;
  }
  char temporary[80];
  int fd = -1;
  for (unsigned attempt = 0; attempt < 32; attempt++) {
    snprintf(temporary, sizeof temporary, ".ziran-write-%ld-%u", (long)getpid(),
             ++space->temporary);
    fd = openat(parent_fd, temporary, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd >= 0 || errno != EEXIST) {
      break;
    }
  }
  if (fd < 0) {
    return -1;
  }
  int error = 0;
  if (write_all(fd, text, length) || fchmod(fd, mode) || sync_file(fd)) {
    error = errno;
  }
  if (close(fd) && !error) {
    error = errno;
  }
  if (!error && renameat(parent_fd, temporary, parent_fd, name)) {
    error = errno;
  }
  if (error) {
    unlinkat(parent_fd, temporary, 0);
    errno = error;
    return -1;
  }
  return 0;
}

static int remove_path(int fd, const char *name) {
  struct stat state;
  if (fstatat(fd, name, &state, AT_SYMLINK_NOFOLLOW) < 0) {
    return -1;
  }
  if (!S_ISREG(state.st_mode) && !S_ISDIR(state.st_mode)) {
    errno = S_ISLNK(state.st_mode) ? ELOOP : EINVAL;
    return -1;
  }
  return unlinkat(fd, name, S_ISDIR(state.st_mode) ? AT_REMOVEDIR : 0);
}

#include "filesystem-host.h"

static ZxValue request(ZxRuntime *r, void *context, ZxValue input) {
  ZxNamespace *space = context;
  if (input.type != ZX_STRING || input.heap->length > REQUEST_LIMIT) {
    return failure(r, "invalid-request", "Expected a bounded JSON request");
  }
  ZxValue object = ziran_json_host_read(r, input).value;
  if (object.type != ZX_OBJECT) {
    return failure(r, "invalid-request", "Expected a JSON object");
  }
  ZxValue action = field(r, object, "op");
  if (action.type != ZX_STRING || action.heap->length > 6) {
    return failure(r, "invalid-request", "Expected a filesystem operation");
  }
  size_t size;
  char *op = zx_to_utf8_bytes(r, action, &size);
  if (size == 2 && !memcmp(op, "fs", 2)) {
    free(op);
    return fs_request(r, space, object);
  }
  int pwd = size == 3 && !memcmp(op, "pwd", 3);
  int cd = size == 2 && !memcmp(op, "cd", 2);
  int list = size == 4 && !memcmp(op, "list", 4);
  int read = size == 4 && !memcmp(op, "read", 4);
  int write = size == 5 && !memcmp(op, "write", 5);
  int mkdir = size == 5 && !memcmp(op, "mkdir", 5);
  int remove = size == 6 && !memcmp(op, "remove", 6);
  free(op);
  if (!pwd && !cd && !list && !read && !write && !mkdir && !remove) {
    return failure(r, "invalid-request", "Unknown filesystem operation");
  }
  if (pwd) {
    return outcome(r, "cwd", zx_utf8(r, space->cwd));
  }
  ZxValue value = field(r, object, "path");
  if (value.type == ZX_VOID && list) {
    value = zx_utf8(r, ".");
  }
  if (!scalar_string(value) || value.heap->length >= PATH_LIMIT) {
    return system_error(r, value.type == ZX_STRING && value.heap->length >= PATH_LIMIT
                               ? ENAMETOOLONG
                               : EINVAL);
  }
  char path[PATH_LIMIT];
  char *raw = zx_to_utf8_bytes(r, value, &size);
  int error = size >= PATH_LIMIT             ? ENAMETOOLONG
              : memchr(raw, '\0', size)      ? EINVAL
              : normalized(space, raw, path) ? 0
                                             : errno;
  free(raw);
  if (error) {
    return system_error(r, error);
  }
  if (cd || list) {
    int fd = directory(space, path);
    if (fd < 0) {
      return system_error(r, errno);
    }
    if (list) {
      return list_entries(r, fd);
    }
    close(fd);
    strcpy(space->cwd, path);
    return outcome(r, "cwd", zx_utf8(r, space->cwd));
  }
  const char *name;
  int fd = parent(space, path, &name);
  if (fd < 0) {
    return system_error(r, errno);
  }
  if (read) {
    int file = regular(fd, name, O_RDONLY);
    close_after(fd, file);
    if (file < 0) {
      return system_error(r, errno);
    }
    ZxValue result = read_text(r, file);
    close(file);
    return result;
  }
  // Browser filesystem calls are synchronous within one runtime. The command
  // host holds the mount's Web Lock across load, execution and persistence.
#ifndef __EMSCRIPTEN__
  if (flock(fd, LOCK_EX | LOCK_NB)) {
    error = errno;
    close(fd);
    return system_error(r, error);
  }
#endif
  int result;
  if (write) {
    ZxValue text = field(r, object, "text"), append = field(r, object, "append");
    if (!scalar_string(text) || (append.type != ZX_VOID && append.type != ZX_BOOLEAN)) {
      close(fd);
      return failure(r, "invalid-request",
                     "Expected UTF-8 text and an optional append flag");
    }
    if (text.heap->length > TEXT_LIMIT) {
      close(fd);
      return system_error(r, EFBIG);
    }
    char *bytes = zx_to_utf8_bytes(r, text, &size);
    if (size > TEXT_LIMIT) {
      errno = EFBIG;
      result = -1;
    } else if (zx_truth(append)) {
      result = append_text(fd, name, bytes, size);
    } else {
      result = replace_text(space, fd, name, bytes, size);
    }
    error = errno;
    free(bytes);
    errno = error;
  } else if (mkdir) {
    result = mkdirat(fd, name, 0700);
  } else {
    result = remove_path(fd, name);
  }
  close_after(fd, result);
  return result == 0 ? outcome(r, NULL, zx_void()) : system_error(r, errno);
}

static void drop(void *context) {
  ZxNamespace *space = context;
  while (space->resources) {
    fs_release(space, space->resources);
  }
  if (space->root >= 0) {
    close(space->root);
  }
#ifdef __EMSCRIPTEN__
  zx_dispose(&space->codec);
#endif
  free(space->transfer);
  free(space);
}

#ifdef __EMSCRIPTEN__
static ptrdiff_t call_web(void *state, ptrdiff_t length, const uint16_t **response) {
  ZxNamespace *space = state;
  // Keep reply storage alive until the browser copies it. Each call owns a
  // separate codec, so no request can accumulate in the guest runtime.
  ZxRuntime *r = &space->codec;
  zx_dispose(r);
  // The command host mounts its working directory just before guest startup.
  if (space->root < 0) {
    char *root = zx_namespace_web_root(zx_app_root);
    if (root) {
      space->root = open(root, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
      free(root);
    }
  }
  ZxValue output;
  if (space->root < 0) {
    output = system_error(r, ENODEV);
  } else {
    ZxValue input = zx_void();
    if (length >= 0 && length <= REQUEST_LIMIT) {
      uint16_t *units = malloc((length + 1) * sizeof *units);
      if (!units) {
        return -1;
      }
      zx_web_request_units(0, length, units);
      input = zx_string(r, units, length);
      free(units);
    }
    output = request(r, space, input);
  }
  *response = output.heap->text;
  return (ptrdiff_t)output.heap->length;
}
#endif

static ZxNamespace *attach(ZxRuntime *r, int fd) {
  ZxNamespace *space = calloc(1, sizeof(*space));
  if (!space) {
    if (fd >= 0) {
      close_after(fd, -1);
    }
    return NULL;
  }
  space->root = fd;
  strcpy(space->cwd, "/");
#ifdef __EMSCRIPTEN__
  (void)r;
  zx_web_register_service("namespace", call_web, drop, space);
#else
  zx_register_service(r, "namespace", request, space, drop);
#endif
  return space;
}

ZxNamespace *zx_namespace_prepare_root(ZxRuntime *r, const char *root) {
  if (!root || !*root) {
    errno = ENODEV;
    return NULL;
  }
  int fd = open(root, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  return fd < 0 ? NULL : attach(r, fd);
}

void zx_namespace_prepare(ZxRuntime *r, void *platform) {
  (void)platform;
#ifdef __EMSCRIPTEN__
  if (!attach(r, -1)) {
    zx_error("namespace: cannot allocate browser filesystem context");
  }
#else
  const char *root = getenv("ZX_NAMESPACE_ROOT");
  if (!zx_namespace_prepare_root(r, root)) {
    zx_error("namespace: cannot open the explicitly configured ZX_NAMESPACE_ROOT");
  }
#endif
}
