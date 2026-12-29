/* One subscription owns a cursor and a change stream. Stage refreshes away
 * from published rows so a failed page cannot erase the last good listing. */
#include "file-values.h"

static int directory_generation;

static zx_value sort_key(zx_value entry, zx_value mode, zx_value name) {
  if (string_is(mode, "modified")) {
    return get_field(entry, "modified");
  }
  if (string_is(mode, "size")) {
    return get_field(entry, "size");
  }
  if (string_is(mode, "type")) {
    for (int i = (int)zxv_length(name) - 1; i > 0; i--) {
      if (zxv_char_code(name, i) == '.') {
        return zxv_method1(name, "slice", zxv_number(i));
      }
    }
    return zxv_string("");
  }
  return name;
}

static zx_value compare_files(zx_value reverse, zx_value args) {
  zx_value left = zxv_get(args, zxv_number(0));
  zx_value right = zxv_get(args, zxv_number(1));
  int a = zxv_truth(get_field(left, "directory")),
      b = zxv_truth(get_field(right, "directory"));
  if (a != b) {
    return zxv_number(b - a);
  }
  zx_value x = get_field(left, "key"), y = get_field(right, "key");
  if (zxv_equal(x, y)) {
    x = get_field(left, "name");
    y = get_field(right, "name");
  }
  if (zxv_equal(x, y)) {
    x = get_field(get_field(left, "file"), "name");
    y = get_field(get_field(right, "file"), "name");
  }
  if (zxv_equal(x, y)) {
    return zxv_number(0);
  }
  return zxv_number(zxv_less_equal(x, y) == zxv_truth(reverse) ? 1 : -1);
}

zx_value directory_sort(zx_value entries, zx_value options) {
  zx_value decorated = zxv_array();
  zx_value mode = get_field(options, "sort");
  for (int i = 0; i < zxv_length(entries); i++) {
    zx_value entry = zxv_get(entries, zxv_number(i));
    zx_value item = zxv_object();
    zx_value name = zxv_method0(get_field(entry, "name"), "toLowerCase");
    put_field(item, "name", name);
    put_field(item, "file", entry);
    put_field(item, "key", sort_key(entry, mode, name));
    put_field(item, "directory",
              zxv_boolean(string_is(get_field(entry, "kind"), "directory")));
    append_value(decorated, item);
  }
  zxv_method1(decorated, "sort",
              zxv_bind(compare_files, get_field(options, "reverse")));
  zx_value result = zxv_array();
  for (int i = 0; i < zxv_length(decorated); i++) {
    append_value(result, get_field(zxv_get(decorated, zxv_number(i)), "file"));
  }
  return result;
}

static void changed(zx_value directory) {
  put_field(directory, "version",
            zxv_number(zxv_as_number(get_field(directory, "version")) + 1));
}

static void directory_page(zx_value model, zx_value page) {
  put_field(model, "cursor", zxv_number(0));
  if (!succeeded(page)) {
    put_field(model, "error", get_field(page, "message"));
    put_field(model, "loading", zxv_boolean(0));
    put_field(model, "staged", zxv_undefined());
    changed(model);
    return;
  }
  zx_value options = get_field(model, "options");
  zx_value staged = get_field(model, "staged");
  zx_value entries = get_field(page, "entries");
  double hidden = zxv_as_number(get_field(model, "stagedHidden"));
  for (int i = 0; i < zxv_length(entries); i++) {
    zx_value entry = zxv_get(entries, zxv_number(i));
    int dot = zxv_char_code(get_field(entry, "name"), 0) == '.';
    hidden += dot;
    if (!dot || zxv_truth(get_field(options, "hidden"))) {
      append_value(staged, entry);
    }
  }
  put_field(model, "stagedHidden", zxv_number(hidden));
  zx_value cursor = get_field(page, "cursor");
  put_field(model, "cursor", cursor);
  put_field(model, "loading", zxv_boolean(zxv_truth(cursor)));
  if (!zxv_truth(cursor) ||
      (!zxv_truth(get_field(model, "published")) && zxv_length(staged))) {
    put_field(model, "entries", directory_sort(staged, options));
    put_field(model, "hiddenCount", zxv_number(hidden));
    put_field(model, "published", zxv_boolean(1));
    changed(model);
  }
  if (!zxv_truth(cursor)) {
    put_field(model, "staged", zxv_undefined());
  }
}

void directory_refresh(zx_value model) {
  if (zxv_truth(get_field(model, "closed"))) {
    return;
  }
  close_handle(model, "cursor");
  put_field(model, "generation", zxv_number(++directory_generation));
  put_field(model, "error", zxv_string(""));
  put_field(model, "staged", zxv_array());
  put_field(model, "stagedHidden", zxv_number(0));
  zx_value path = get_field(model, "path");
  if (zxv_truth(get_field(get_field(model, "options"), "watch")) &&
      !zxv_truth(get_field(model, "watcher"))) {
    zx_value watch = filesystem_request(path_request("watch", path));
    put_field(
        model, "retryWatch",
        zxv_boolean(!succeeded(watch) && string_is(get_field(watch, "error"), "busy")));
    if (succeeded(watch)) {
      put_field(model, "retryDelay", zxv_number(1500));
      put_field(model, "watcher", get_field(watch, "handle"));
      put_field(model, "watchError", zxv_string(""));
    } else {
      put_field(model, "watchError", get_field(watch, "message"));
    }
  }
  directory_page(model, filesystem_request(path_request("list", path)));
}

zx_value directory_open(zx_value path, zx_value options) {
  zx_value model = zxv_object();
  put_field(model, "path", path);
  put_field(model, "options", options);
  put_field(model, "version", zxv_number(0));
  put_field(model, "hiddenCount", zxv_number(0));
  put_field(model, "nextPoll", zxv_number(0));
  put_field(model, "retryDelay", zxv_number(1500));
  put_field(model, "closed", zxv_boolean(0));
  put_field(model, "watchError", zxv_string(""));
  put_field(model, "entries", zxv_array());
  directory_refresh(model);
  return model;
}

zx_value directory_tick(zx_value model, double time) {
  if (zxv_truth(get_field(model, "closed"))) {
    return zxv_boolean(0);
  }
  zx_value version = get_field(model, "version");
  zx_value cursor = get_field(model, "cursor");
  zx_value watcher = get_field(model, "watcher");
  if (zxv_truth(cursor)) {
    directory_page(model, filesystem_request(handle_request("next", cursor)));
  } else if (zxv_truth(get_field(model, "retryWatch")) &&
             time >= zxv_as_number(get_field(model, "nextPoll"))) {
    /* Reacquire the subscription and cover the gap with a fresh listing.
     * Limit retries when the session has exhausted its inotify quota. */
    double delay = zxv_as_number(get_field(model, "retryDelay"));
    put_field(model, "nextPoll", zxv_number(time + delay));
    put_field(model, "retryDelay", zxv_number(delay < 15000 ? delay * 2 : 30000));
    directory_refresh(model);
    if (zxv_truth(get_field(model, "watcher"))) {
      put_field(model, "nextPoll", zxv_number(time + 180));
    }
  } else if (zxv_truth(watcher) &&
             time >= zxv_as_number(get_field(model, "nextPoll"))) {
    put_field(model, "nextPoll", zxv_number(time + 180));
    zx_value events = filesystem_request(handle_request("poll", watcher));
    if (!succeeded(events)) {
      close_handle(model, "watcher");
      put_field(model, "watchError", get_field(events, "message"));
      changed(model);
    } else if (zxv_truth(get_field(events, "changed"))) {
      if (zxv_truth(get_field(events, "detached"))) {
        close_handle(model, "watcher");
      }
      directory_refresh(model);
    }
  }
  return zxv_boolean(!zxv_equal(get_field(model, "version"), version));
}

void directory_close(zx_value model) {
  close_handle(model, "cursor");
  close_handle(model, "watcher");
  put_field(model, "closed", zxv_boolean(1));
  put_field(model, "loading", zxv_boolean(0));
  put_field(model, "staged", zxv_undefined());
}
