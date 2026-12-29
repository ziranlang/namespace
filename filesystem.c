#include <ziran_value.h>

zx_value namespace_request(zx_value request);

static void copy_field(zx_value wire, zx_value request, const char *name) {
  zx_value key = zxv_string(name);
  zx_value value = zxv_get(request, key);
  if (!zxv_equal(value, zxv_undefined()) && !zxv_equal(value, zxv_null())) {
    zxv_set(wire, key, value);
  }
}

zx_value filesystem_request(zx_value request) {
  // Lua tables and typed records share field access, but not Object.keys.
  zx_value wire = zxv_object();
  copy_field(wire, request, "action");
  copy_field(wire, request, "path");
  copy_field(wire, request, "destination");
  copy_field(wire, request, "expected");
  copy_field(wire, request, "direct");
  copy_field(wire, request, "handle");
  copy_field(wire, request, "source");
  copy_field(wire, request, "target");
  copy_field(wire, request, "limit");
  copy_field(wire, request, "bytes");
  copy_field(wire, request, "gid");
  copy_field(wire, request, "mode");
  copy_field(wire, request, "modified");
  zxv_set(wire, zxv_string("op"), zxv_string("fs"));
  zxv_set(wire, zxv_string("version"), zxv_number(1));
  return namespace_request(wire);
}
