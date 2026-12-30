#ifndef ZIRAN_NAMESPACE_FILE_H
#define ZIRAN_NAMESPACE_FILE_H
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zx.h>

/* Files in the host's rooted namespace for C programs. The C library's own
 * files are private to the image. Failures set errno. */
typedef enum {
  ZIRAN_FILE_NONE,
  ZIRAN_FILE_REGULAR,
  ZIRAN_FILE_DIRECTORY
} ZiranFileKind;

#define ZIRAN_FILE_CHUNK 65536
#define ZIRAN_FILE_RAW 1048576

static inline zx_value ziran_file_request(zx_value args) {
  return zx_call(zx_import("ziran/namespace/filesystem", "filesystem"), args);
}

static inline int ziran_file_ok(zx_value reply) {
  if (zx_truth(zx_get(reply, "ok"))) {
    return 1;
  }
  errno = zx_equal(zx_get(reply, "error"), "not-found") ? ENOENT : EIO;
  return 0;
}

/* Return the kind of PATH and store a file's size. */
static inline ZiranFileKind ziran_file_stat(const char *path, size_t *size) {
  *size = 0;
  zx_value reply = ziran_file_request(zx_props("action", "stat", "path", path));
  if (!ziran_file_ok(reply)) {
    return ZIRAN_FILE_NONE;
  }
  zx_value entry = zx_get(reply, "entry"), kind = zx_get(entry, "kind");
  if (zx_equal(kind, "directory")) {
    return ZIRAN_FILE_DIRECTORY;
  }
  if (!zx_equal(kind, "file")) {
    return ZIRAN_FILE_NONE;
  }
  *size = (size_t)zx_number(zx_get(entry, "size"));
  return ZIRAN_FILE_REGULAR;
}

/* Return the owned bytes of a regular file, followed by a zero byte. */
static inline unsigned char *ziran_file_read(const char *path, size_t *length) {
  size_t size, at = 0;
  *length = 0;
  if (ziran_file_stat(path, &size) != ZIRAN_FILE_REGULAR) {
    return NULL;
  }
  unsigned char *data = size < SIZE_MAX ? malloc(size + 1) : NULL;
  if (!data) {
    errno = ENOMEM;
    return NULL;
  }
  zx_value reply = ziran_file_request(zx_props("action", "openRead", "path", path));
  if (!ziran_file_ok(reply)) {
    free(data);
    return NULL;
  }
  zx_value handle = zx_get(reply, "handle"), service = zxv_service("namespace");
  char request[128];
  snprintf(request, sizeof(request),
           "{\"op\":\"fs\",\"version\":1,\"action\":\"readRaw\",\"handle\":%d,"
           "\"limit\":%d}",
           (int)zx_number(handle), ZIRAN_FILE_RAW);
  zx_value wire = zxv_string(request);
  int ok = 1;
  /* Bytes arrive as one string and are copied in bulk. */
  for (;;) {
    reply = zx_call(service, wire);
    size_t count = zxv_is_string(reply) ? (size_t)zxv_length(reply) : 0;
    ok = count && count - 1 <= size - at && zxv_char_code(reply, 0) == 'b';
    if (ok && count > 1) {
      if (zxv_is_bytes(reply)) {
        char *block = zxv_utf8(reply);
        ok = block != NULL;
        if (ok) {
          memcpy(data + at, block + 1, count - 1);
        }
        free(block);
      } else {
        /* The web service bridge carries each raw byte in a UTF-16 unit.
         * Encoding those units as UTF-8 would expand bytes above 127. */
        unsigned short *units = malloc(count * sizeof(*units));
        ok = units && zxv_unit_data(reply, units, count) == count;
        for (size_t i = 1; ok && i < count; i++) {
          ok = units[i] <= 255;
          data[at + i - 1] = (unsigned char)units[i];
        }
        free(units);
      }
      at += count - 1;
    }
    if (!ok || count == 1) {
      break;
    }
  }
  ziran_file_request(zx_props("action", "close", "handle", handle));
  /* A size change while reading leaves an incomplete copy. */
  if (!ok || at != size) {
    free(data);
    errno = EIO;
    return NULL;
  }
  data[size] = 0;
  *length = size;
  return data;
}

/* Create or replace a file. Returns 1 once every byte is stored. */
static inline int ziran_file_write(const char *path, const void *data, size_t size) {
  const unsigned char *in = data;
  zx_value reply = ziran_file_request(zx_props("action", "unlink", "path", path));
  if (!ziran_file_ok(reply) && errno != ENOENT) {
    return 0;
  }
  reply = ziran_file_request(zx_props("action", "openWrite", "path", path));
  if (!ziran_file_ok(reply)) {
    return 0;
  }
  zx_value handle = zx_get(reply, "handle");
  for (size_t at = 0; at < size;) {
    size_t count = size - at < ZIRAN_FILE_CHUNK ? size - at : ZIRAN_FILE_CHUNK;
    zx_value bytes = zx_array();
    for (size_t i = 0; i < count; i++) {
      zx_set(bytes, i, in[at + i]);
    }
    if (!ziran_file_ok(ziran_file_request(
            zx_props("action", "write", "handle", handle, "bytes", bytes)))) {
      ziran_file_request(zx_props("action", "close", "handle", handle));
      return 0;
    }
    at += count;
  }
  return ziran_file_ok(
      ziran_file_request(zx_props("action", "finish", "handle", handle)));
}

static inline void ziran_file_free_names(char **names, int count) {
  for (int i = 0; i < count; i++) {
    free(names[i]);
  }
  free(names);
}

/* List at most LIMIT visible names of one kind. Returns NULL with a count of
 * zero for an empty listing or a failure. */
static inline char **ziran_file_names(const char *path, ZiranFileKind kind, int limit,
                                      int *count) {
  char **names = NULL;
  *count = 0;
  zx_value page = ziran_file_request(zx_props("action", "list", "path", path));
  while (ziran_file_ok(page)) {
    zx_value entries = zx_get(page, "entries"), cursor = zx_get(page, "cursor");
    int total = (int)zxv_length(entries), ok = 1;
    for (int i = 0; i < total && *count < limit; i++) {
      zx_value entry = zx_get(entries, i);
      if (!zx_equal(zx_get(entry, "kind"),
                    kind == ZIRAN_FILE_DIRECTORY ? "directory" : "file")) {
        continue;
      }
      char *name = zxv_utf8(zx_get(entry, "name"));
      if (name && name[0] == '.') {
        free(name);
        continue;
      }
      char **next = name ? realloc(names, ((size_t)*count + 1) * sizeof(*names)) : NULL;
      if (!next) {
        free(name);
        ok = 0;
        break;
      }
      names = next;
      names[(*count)++] = name;
    }
    if (!ok || *count == limit || !zx_truth(cursor)) {
      if (zx_truth(cursor)) {
        ziran_file_request(zx_props("action", "close", "handle", cursor));
      }
      if (ok) {
        return names;
      }
      break;
    }
    page = ziran_file_request(zx_props("action", "next", "handle", cursor));
  }
  ziran_file_free_names(names, *count);
  *count = 0;
  return NULL;
}
#endif
