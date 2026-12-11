#include <ziran_value.h>

static zx_value failure(const char *error, const char *message) {
  zx_value result = zxv_object();
  zxv_set(result, zxv_string("ok"), zxv_boolean(0));
  zxv_set(result, zxv_string("error"), zxv_string(error));
  zxv_set(result, zxv_string("message"), zxv_string(message));
  return result;
}

zx_value namespace_request(zx_value request) {
  zx_value wire = zxv_json_stringify(request);
  zx_value reply = zxv_call1(zxv_service("namespace"), wire);
  if (zxv_equal(reply, zxv_undefined())) {
    return failure("unavailable", "Namespace is unavailable");
  }
  zx_value parsed = zxv_json_parse_safe(reply);
  zx_value result = zxv_get(parsed, zxv_string("value"));
  if (zxv_equal(zxv_typeof(result), zxv_string("object")) &&
      !zxv_equal(result, zxv_null()) && !zxv_is_array(result)) {
    zx_value ok = zxv_get(result, zxv_string("ok"));
    if (zxv_equal(ok, zxv_boolean(1)) ||
        (zxv_equal(ok, zxv_boolean(0)) &&
         zxv_is_string(zxv_get(result, zxv_string("error"))) &&
         zxv_is_string(zxv_get(result, zxv_string("message"))))) {
      return result;
    }
  }
  return failure("protocol", "Invalid namespace reply");
}
