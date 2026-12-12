#ifndef ZIRAN_NAMESPACE_FILE_VALUES_H
#define ZIRAN_NAMESPACE_FILE_VALUES_H
#include <ziran_value.h>

zx_value filesystem_request(zx_value request);

static zx_value get_field(zx_value object, const char *key) {
  return zxv_get(object, zxv_string(key));
}

static void put_field(zx_value object, const char *key, zx_value value) {
  zxv_set(object, zxv_string(key), value);
}

static void append_value(zx_value array, zx_value value) {
  zxv_set(array, zxv_number(zxv_length(array)), value);
}

static int string_is(zx_value text, const char *literal) {
  return zxv_equal(text, zxv_string(literal));
}

static int succeeded(zx_value reply) {
  return zxv_truth(get_field(reply, "ok"));
}

static zx_value file_error(const char *error, const char *message) {
  zx_value out = zxv_object();
  put_field(out, "ok", zxv_boolean(0));
  put_field(out, "error", zxv_string(error));
  put_field(out, "message", zxv_string(message));
  return out;
}

static zx_value path_request(const char *action, zx_value path) {
  zx_value request = zxv_object();
  put_field(request, "action", zxv_string(action));
  put_field(request, "path", path);
  return request;
}

static zx_value handle_request(const char *action, zx_value handle) {
  zx_value request = zxv_object();
  put_field(request, "action", zxv_string(action));
  put_field(request, "handle", handle);
  return request;
}

static void close_handle(zx_value owner, const char *key) {
  zx_value handle = get_field(owner, key);
  if (zxv_truth(handle)) {
    filesystem_request(handle_request("close", handle));
    put_field(owner, key, zxv_number(0));
  }
}
#endif
