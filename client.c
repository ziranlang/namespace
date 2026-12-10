#include "zx/json.h"

static ZxValue field(ZxRuntime *r, ZxValue object, const char *key) {
  return zx_get(r, object, zx_utf8(r, key));
}

static ZxValue failure(ZxRuntime *r, const char *error, const char *message) {
  ZxValue keys[] = {zx_utf8(r, "ok"), zx_utf8(r, "error"), zx_utf8(r, "message")};
  ZxValue values[] = {zx_boolean(0), zx_utf8(r, error), zx_utf8(r, message)};
  return zx_object(r, keys, values, 3);
}

static ZxValue request(ZxRuntime *r, ZxValue self, const ZxValue *args, size_t count) {
  (void)self;
  if (count != 2) {
    return failure(r, "protocol", "Invalid namespace reply");
  }
  ZxValue wire = zx_json_stringify(r, args[1]);
  ZxValue reply = zx_call(r, args[0], &wire, 1);
  if (reply.type == ZX_VOID) {
    return failure(r, "unavailable", "Namespace is unavailable");
  }
  ZxValue result = field(r, zx_json_parse(r, reply, 1), "value");
  if (result.type == ZX_OBJECT) {
    ZxValue ok = field(r, result, "ok");
    if (ok.type == ZX_BOOLEAN &&
        (ok.number != 0 || (field(r, result, "error").type == ZX_STRING &&
                            field(r, result, "message").type == ZX_STRING))) {
      return result;
    }
  }
  return failure(r, "protocol", "Invalid namespace reply");
}

void zx_namespace_register(ZxRuntime *r, void *platform) {
  (void)platform;
  zx_register_native(r, "namespace.request", request);
}
