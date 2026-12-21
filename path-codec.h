#ifndef ZIRAN_NAMESPACE_PATH_CODEC_H
#define ZIRAN_NAMESPACE_PATH_CODEC_H
#include "zx/runtime.h"
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum { ZX_FS_PATH_CAPACITY = 4096 };

static inline int scalar_string(ZxValue text) {
  if (text.type != ZX_STRING) {
    return 0;
  }
  for (size_t i = 0; i < text.heap->length; i++) {
    uint16_t unit = text.heap->text[i];
    if (unit >= 0xd800 && unit <= 0xdfff) {
      if (unit >= 0xdc00 || ++i == text.heap->length || text.heap->text[i] < 0xdc00 ||
          text.heap->text[i] > 0xdfff) {
        return 0;
      }
    }
  }
  return 1;
}

static inline int fs_hex(unsigned char c) {
  if (c >= '0' && c <= '9') {
    return c - '0';
  }
  if (c >= 'a' && c <= 'f') {
    return c - 'a' + 10;
  }
  if (c >= 'A' && c <= 'F') {
    return c - 'A' + 10;
  }
  return -1;
}

/* Reversible display spelling. Keep ordinary Unicode intact and never mistake
 * a literal backslash for an escaped byte. */
static inline size_t fs_sequence(const unsigned char *p) {
  unsigned c = *p;
  if (c < 128) {
    return (c >= 32 && c != 127) ? 1 : 0;
  }
  if (c < 194 || c > 244) {
    return 0;
  }
  int n = c < 224 ? 2 : c < 240 ? 3 : 4;
  for (int i = 1; i < n; i++) {
    if ((p[i] & 192) != 128) {
      return 0;
    }
  }
  if ((c == 224 && p[1] < 160) || (c == 237 && p[1] >= 160) ||
      (c == 240 && p[1] < 144) || (c == 244 && p[1] >= 144)) {
    return 0;
  }
  return n;
}

static inline ZxValue fs_display(ZxRuntime *r, const char *raw) {
  static const char hex[] = "0123456789ABCDEF";

  size_t at = 0;
  if (strlen(raw) >= ZX_FS_PATH_CAPACITY) {
    return zx_void();
  }
  char *display = malloc(4 * strlen(raw) + 1);
  if (!display) {
    return zx_void();
  }
  for (const unsigned char *p = (const unsigned char *)raw; *p;) {
    size_t n = fs_sequence(p);
    if (!n) {
      display[at++] = '\\';
      display[at++] = 'x';
      display[at++] = hex[*p >> 4];
      display[at++] = hex[*p & 15];
      p++;
    } else {
      if (*p == '\\') {
        display[at++] = '\\';
      }
      memcpy(display + at, p, n);
      at += n;
      p += n;
    }
  }
  ZxValue result = zx_utf8_bytes(r, display, at);
  free(display);
  return result;
}

static inline int fs_decode(ZxRuntime *r, ZxValue text, char *path) {
  if (!scalar_string(text) || text.heap->length >= 4 * ZX_FS_PATH_CAPACITY) {
    return EINVAL;
  }
  size_t length;
  char *raw = zx_to_utf8_bytes(r, text, &length);
  size_t at = 0;
  int error = 0;
  for (size_t i = 0; i < length; i++) {
    unsigned char c = raw[i];
    if (c == '\\') {
      if (raw[i + 1] == '\\') {
        i++;
      } else if (i + 3 < length && raw[i + 1] == 'x' && fs_hex(raw[i + 2]) >= 0 &&
                 fs_hex(raw[i + 3]) >= 0) {
        c = (unsigned char)((fs_hex(raw[i + 2]) << 4) | fs_hex(raw[i + 3]));
        i += 3;
        if (c == '/') {
          error = EINVAL;
          break;
        }
      } else {
        error = EINVAL;
        break;
      }
    }
    if (!c || at >= ZX_FS_PATH_CAPACITY - 1) {
      error = c ? ENAMETOOLONG : EINVAL;
      break;
    }
    raw[at++] = (char)c;
  }
  raw[at] = 0;
  if (!error) {
    memcpy(path, raw, at + 1);
  }
  free(raw);
  return error;
}

/* Borrow the root and return an owned descriptor. Require a canonical virtual
 * path and reject special files before opening a leaf. */
static inline int fs_open_rooted(int root_fd, const char *path) {
  if (!path || path[0] != '/' || strlen(path) >= ZX_FS_PATH_CAPACITY) {
    errno = EINVAL;
    return -1;
  }
  int fd = openat(root_fd, ".", O_DIRECTORY | O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    return -1;
  }
  for (const char *part = path + 1; *part;) {
    size_t n = strcspn(part, "/");
    char name[ZX_FS_PATH_CAPACITY];
    memcpy(name, part, n);
    name[n] = 0;
    int error = 0;
    struct stat st;
    if (!n || !strcmp(name, ".") || !strcmp(name, "..")) {
      error = EINVAL;
    } else if (fstatat(fd, name, &st, AT_SYMLINK_NOFOLLOW)) {
      error = errno;
    } else if (S_ISLNK(st.st_mode)) {
      error = ELOOP;
    } else if (!S_ISDIR(st.st_mode) && !S_ISREG(st.st_mode)) {
      error = EINVAL;
    }
    int next = -1;
    if (!error) {
      next = openat(fd, name,
                    O_NOFOLLOW | O_NONBLOCK | O_RDONLY | O_CLOEXEC |
                        (part[n] ? O_DIRECTORY : 0));
      if (next < 0 || fstat(next, &st)) {
        error = errno;
      } else if (!S_ISDIR(st.st_mode) && !S_ISREG(st.st_mode)) {
        error = EINVAL;
      }
    }
    close(fd);
    if (error) {
      if (next >= 0) {
        close(next);
      }
      errno = error;
      return -1;
    }
    fd = next;
    part += n + (part[n] == '/');
  }
  return fd;
}
#endif
