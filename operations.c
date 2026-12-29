/* Each step advances one frame, page or 64 KiB chunk. Frames point only to
 * their parent, so completing a directory releases its last page immediately. */
#include "file-values.h"

static int next_job_id;

static void increment(zx_value owner, const char *key, double amount) {
  put_field(owner, key, zxv_number(zxv_as_number(get_field(owner, key)) + amount));
}

static zx_value task_request(zx_value task, const char *action) {
  zx_value request = path_request(action, get_field(task, "path"));
  zx_value expected = get_field(task, "expected");
  if (zxv_truth(expected)) {
    put_field(request, "expected", expected);
  }
  zx_value dest = get_field(task, "destination");
  if (zxv_truth(dest)) {
    put_field(request, "destination", dest);
  }
  return filesystem_request(request);
}

static zx_value new_frame(zx_value task, zx_value parent) {
  zx_value frame = zxv_object();
  put_field(frame, "task", task);
  put_field(frame, "parent", parent);
  return frame;
}

static void release_frames(zx_value job) {
  zx_value frame = get_field(job, "frame");
  while (zxv_truth(frame)) {
    close_handle(frame, "reader");
    close_handle(frame, "writer");
    close_handle(frame, "cursor");
    frame = get_field(frame, "parent");
  }
  put_field(job, "frame", zxv_undefined());
}

static void record_result(zx_value job, zx_value reply) {
  zx_value results = get_field(job, "results");
  zx_value task = zxv_get(get_field(job, "tasks"), zxv_number(zxv_length(results)));
  zx_value result = zxv_object();
  put_field(result, "path", get_field(task, "path"));
  put_field(result, "ok", zxv_boolean(succeeded(reply)));
  put_field(result, "committed",
            zxv_number(zxv_as_number(get_field(job, "committed")) -
                       zxv_as_number(get_field(job, "before"))));
  if (succeeded(reply)) {
    increment(job, "completed", 1);
    zx_value dest = get_field(reply, "path");
    if (!zxv_truth(dest)) {
      dest = get_field(task, "destination");
    }
    if (!zxv_truth(dest)) {
      dest = get_field(task, "path");
    }
    put_field(result, "destination", dest);
    zx_value action = get_field(task, "action");
    if (!string_is(action, "delete") && !string_is(action, "purge") &&
        !string_is(action, "chmod") && !string_is(action, "chgrp") &&
        !zxv_truth(get_field(reply, "retained"))) {
      zx_value stat = filesystem_request(path_request("stat", dest));
      if (succeeded(stat)) {
        zx_value inverse =
            path_request(string_is(action, "trash") ? "restore" : "trash", dest);
        if (string_is(action, "move") || string_is(action, "rename")) {
          put_field(inverse, "action", action);
          put_field(inverse, "destination", get_field(task, "path"));
        }
        int empty = zxv_truth(get_field(task, "emptyOnly"));
        if (empty) {
          put_field(inverse, "emptyOnly", zxv_boolean(1));
        }
        // Undo restores the parent before its children. Redo moves those children
        // first, so identify the parent by ID and check its contents again.
        const char *key =
            empty && (string_is(action, "restore") || string_is(action, "mkdir"))
                ? "id"
                : "revision";
        put_field(inverse, "expected", get_field(get_field(stat, "entry"), key));
        append_value(get_field(job, "inverse"), inverse);
      } else {
        put_field(result, "message", get_field(stat, "message"));
      }
    }
    if (zxv_truth(get_field(reply, "warning"))) {
      put_field(result, "message", get_field(reply, "warning"));
    }
  } else {
    increment(job, "failed", 1);
    put_field(result, "error", get_field(reply, "error"));
    put_field(result, "message", get_field(reply, "message"));
  }
  append_value(results, result);
  put_field(job, "before", get_field(job, "committed"));
  release_frames(job);
  if (zxv_length(results) == zxv_as_number(get_field(job, "total"))) {
    const char *state =
        zxv_truth(get_field(job, "failed"))
            ? (zxv_truth(get_field(job, "committed")) ? "partial" : "failed")
            : "done";
    put_field(job, "status", zxv_string(state));
  }
}

static void complete_frame(zx_value job, zx_value frame, zx_value reply) {
  if (!succeeded(reply)) {
    record_result(job, reply);
    return;
  }
  zx_value task = get_field(frame, "task");
  zx_value action = get_field(task, "action");
  zx_value parent = get_field(frame, "parent");
  if (!zxv_truth(get_field(frame, "created"))) {
    increment(job, "committed", 1);
  }
  if (zxv_truth(get_field(frame, "removeSource")) || string_is(action, "delete") ||
      string_is(action, "purge")) {
    zx_value remove = path_request("unlink", get_field(task, "path"));
    zx_value entry = get_field(frame, "entry");
    put_field(remove, "expected",
              get_field(entry, string_is(get_field(entry, "kind"), "directory")
                                   ? "id"
                                   : "revision"));
    zx_value removed = filesystem_request(remove);
    if (!succeeded(removed)) {
      if (!zxv_truth(get_field(frame, "removeSource"))) {
        increment(job, "committed", -1);
      }
      record_result(job, removed);
      return;
    }
    if (string_is(action, "purge") && !zxv_truth(parent)) {
      zx_value cleanup = task_request(task, "forget");
      if (!succeeded(cleanup)) {
        record_result(job, cleanup);
        return;
      }
    }
  }
  if (zxv_truth(parent)) {
    put_field(job, "frame", parent);
  } else {
    record_result(job, reply);
  }
}

static int preserve_target(zx_value job, zx_value task, zx_value *inverse) {
  zx_value replace = get_field(task, "replace");
  zx_value restore = zxv_undefined();
  if (zxv_truth(replace)) {
    zx_value trash = path_request("trash", get_field(task, "destination"));
    put_field(trash, "expected", replace);
    zx_value saved = filesystem_request(trash);
    if (!succeeded(saved)) {
      record_result(job, saved);
      return 0;
    }
    zx_value path = get_field(saved, "path");
    restore = path_request("restore", path);
    zx_value info = filesystem_request(path_request("stat", path));
    if (!succeeded(info)) {
      increment(job, "committed", 1);
      record_result(
          job, file_error("partial",
                          "Previous file moved to Trash but could not be inspected"));
      return 0;
    }
    put_field(restore, "expected", get_field(get_field(info, "entry"), "revision"));
  }
  *inverse = restore;
  return 1;
}

static zx_value finish_replacement(zx_value job, zx_value restore, zx_value result) {
  if (zxv_truth(restore)) {
    if (succeeded(result)) {
      append_value(get_field(job, "inverse"), restore);
    } else if (!succeeded(filesystem_request(restore))) {
      increment(job, "committed", 1);
      append_value(get_field(job, "inverse"), restore);
      result = file_error("partial",
                          "Replacement failed. Recover the previous file from Trash.");
    }
  }
  return result;
}

static void transfer_chunk(zx_value job, zx_value frame) {
  zx_value reader = get_field(frame, "reader"), writer = get_field(frame, "writer");
  int verifying = zxv_truth(get_field(frame, "verifying"));
  zx_value request = handle_request(verifying ? "verify" : "transfer", reader);
  put_field(request, "target", writer);
  zx_value reply = filesystem_request(request);
  if (!succeeded(reply)) {
    record_result(job, reply);
    return;
  }
  double count = zxv_as_number(get_field(reply, "count"));
  if (count > 0) {
    increment(job, verifying ? "verifiedBytes" : "bytes", count);
    return;
  }
  if (!verifying && zxv_truth(get_field(get_field(frame, "task"), "verify"))) {
    put_field(frame, "verifying", zxv_boolean(1));
    return;
  }
  /* Keep the old name untouched during transfer and cancellation. Only
   * displace it at EOF, in the same job step as the no-clobber commit. */
  zx_value restore;
  if (!preserve_target(job, get_field(frame, "task"), &restore)) {
    return;
  }
  zx_value finish = handle_request("finish", writer);
  put_field(finish, "source", reader);
  zx_value result = filesystem_request(finish);
  put_field(frame, "writer", zxv_number(0));
  close_handle(frame, "reader");
  result = finish_replacement(job, restore, result);
  complete_frame(job, frame, result);
}

static void accept_page(zx_value job, zx_value frame, zx_value page) {
  if (!succeeded(page)) {
    record_result(job, page);
    return;
  }
  put_field(frame, "entries", get_field(page, "entries"));
  put_field(frame, "cursor", get_field(page, "cursor"));
  put_field(frame, "index", zxv_number(0));
}

static zx_value child_path(zx_value folder, zx_value name) {
  return zxv_concat(zxv_concat(folder, zxv_string("/")), name);
}

/* Apply directories last, so removing search permission cannot strand children.
 * Each committed change owns a separate inverse even on cancellation. */
static void change_mode(zx_value job, zx_value frame) {
  zx_value task = get_field(frame, "task"), entry = get_field(frame, "entry");
  zx_value result = filesystem_request(task);
  if (succeeded(result)) {
    int group = string_is(get_field(task, "action"), "chgrp");
    const char *field = group ? "gid" : "mode";
    zx_value undo = path_request(group ? "chgrp" : "chmod", get_field(task, "path"));
    put_field(undo, field, get_field(entry, field));
    put_field(undo, "expected", get_field(get_field(result, "entry"), "revision"));
    append_value(get_field(job, "inverse"), undo);
  }
  complete_frame(job, frame, result);
}

static int valid_mode(zx_value mode) {
  double number = zxv_as_number(mode);
  return number >= 0 && number <= 0777 && zxv_equal(mode, zxv_number((int)number));
}

static void next_child(zx_value job, zx_value frame) {
  zx_value entries = get_field(frame, "entries");
  zx_value index = get_field(frame, "index");
  zx_value task = get_field(frame, "task");
  if (zxv_as_number(index) < zxv_length(entries)) {
    zx_value entry = zxv_get(entries, index);
    increment(frame, "index", 1);
    zx_value name = get_field(entry, "name");
    zx_value child = path_request("copy", child_path(get_field(task, "path"), name));
    put_field(child, "action", get_field(task, "action"));
    put_field(child, "expected", get_field(entry, "revision"));
    put_field(child, "verify", get_field(task, "verify"));
    put_field(child, "direct", get_field(task, "direct"));
    if (string_is(get_field(task, "action"), "chmod")) {
      zx_value kind = get_field(entry, "kind");
      if (zxv_truth(get_field(entry, "link")) ||
          (!string_is(kind, "directory") && !string_is(kind, "file"))) {
        return;
      }
      put_field(child, "mode",
                get_field(task, string_is(kind, "directory") ? "mode" : "fileMode"));
      if (string_is(kind, "directory")) {
        put_field(child, "fileMode", get_field(task, "fileMode"));
      }
    }
    zx_value dest = get_field(task, "destination");
    if (zxv_truth(dest)) {
      put_field(child, "destination", child_path(dest, name));
    }
    put_field(job, "frame", new_frame(child, frame));
    return;
  }
  zx_value cursor = get_field(frame, "cursor");
  if (zxv_truth(cursor)) {
    put_field(frame, "cursor", zxv_number(0));
    accept_page(job, frame, filesystem_request(handle_request("next", cursor)));
    return;
  }
  if (string_is(get_field(task, "action"), "chmod")) {
    change_mode(job, frame);
    return;
  }
  zx_value result = zxv_object();
  put_field(result, "ok", zxv_boolean(1));
  if (zxv_truth(get_field(frame, "created"))) {
    zx_value request =
        path_request("directoryMetadata", get_field(task, "destination"));
    put_field(request, "expected", get_field(frame, "created"));
    put_field(request, "mode", get_field(get_field(frame, "entry"), "mode"));
    put_field(request, "modified", get_field(get_field(frame, "entry"), "modified"));
    result = filesystem_request(request);
  }
  complete_frame(job, frame, result);
}

static void begin_frame(zx_value job, zx_value frame) {
  zx_value task = get_field(frame, "task");
  zx_value action = get_field(task, "action");
  zx_value path = get_field(task, "path"), dest = get_field(task, "destination");
  if (!zxv_truth(get_field(frame, "parent"))) {
    zx_value canonical = task_request(task, "resolve");
    if (!succeeded(canonical)) {
      record_result(job, canonical);
      return;
    }
    if (string_is(get_field(canonical, "path"), "/") ||
        !zxv_equal(path, get_field(canonical, "path"))) {
      record_result(
          job, file_error("invalid-request", "A canonical, non-root path is required"));
      return;
    }
    if (string_is(action, "copy") || string_is(action, "move") ||
        string_is(action, "rename") || string_is(action, "link") ||
        (string_is(action, "restore") && zxv_truth(get_field(task, "replace")))) {
      zx_value to = filesystem_request(path_request("resolve", dest));
      if (!succeeded(to) || !zxv_equal(dest, get_field(to, "path")) ||
          string_is(dest, "/")) {
        record_result(job, file_error("invalid-destination",
                                      "A canonical destination path is required"));
        return;
      }
    }
    if (string_is(action, "purge")) {
      zx_value trash = filesystem_request(path_request("trashPath", zxv_string("/")));
      if (!succeeded(trash)) {
        record_result(job, trash);
        return;
      }
      zx_value dir = get_field(trash, "path");
      int last = (int)zxv_length(path) - 1;
      while (last > 0 && zxv_char_code(path, last) != '/') {
        last--;
      }
      if (!zxv_equal(zxv_method2(path, "slice", zxv_number(0), zxv_number(last)),
                     dir)) {
        record_result(job, file_error("invalid-request",
                                      "Purge requires a top-level Trash item"));
        return;
      }
    }
  }
  if (string_is(action, "trash") && zxv_truth(get_field(task, "emptyOnly"))) {
    zx_value stat = task_request(task, "stat");
    if (!succeeded(stat)) {
      record_result(job, stat);
      return;
    }
    zx_value entry = get_field(stat, "entry");
    if (!string_is(get_field(entry, "kind"), "directory") ||
        !zxv_truth(get_field(task, "expected")) ||
        !zxv_equal(get_field(entry, "id"), get_field(task, "expected"))) {
      record_result(job, file_error("conflict", "Expected the original folder"));
      return;
    }
    zx_value page = task_request(task, "list");
    if (!succeeded(page)) {
      record_result(job, page);
      return;
    }
    if (zxv_length(get_field(page, "entries")) ||
        zxv_truth(get_field(page, "cursor"))) {
      close_handle(page, "cursor");
      put_field(page, "retained", zxv_boolean(1));
      record_result(job, page);
      return;
    }
    zx_value trash = path_request("trash", path);
    put_field(trash, "expected", get_field(entry, "revision"));
    complete_frame(job, frame, filesystem_request(trash));
    return;
  }
  if (string_is(action, "create") || string_is(action, "mkdir") ||
      string_is(action, "rename") || string_is(action, "trash") ||
      (string_is(action, "restore") && !zxv_truth(get_field(task, "replace"))) ||
      string_is(action, "link")) {
    complete_frame(job, frame, filesystem_request(task));
    return;
  }
  if (string_is(action, "chmod") || string_is(action, "chgrp")) {
    zx_value stat = task_request(task, "stat");
    if (!succeeded(stat)) {
      record_result(job, stat);
      return;
    }
    zx_value entry = get_field(stat, "entry"), files = get_field(task, "fileMode");
    int group = string_is(action, "chgrp");
    int recursive = !group && !zxv_equal(files, zxv_undefined());
    if (!zxv_equal(get_field(entry, "revision"), get_field(task, "expected")) ||
        (!group && !valid_mode(get_field(task, "mode"))) ||
        (recursive &&
         (!valid_mode(files) || !string_is(get_field(entry, "kind"), "directory")))) {
      record_result(job, file_error("invalid-request",
                                    "Expected a revision and valid permission modes"));
      return;
    }
    put_field(frame, "entry", entry);
    if (recursive) {
      accept_page(job, frame, task_request(task, "list"));
    } else {
      change_mode(job, frame);
    }
    return;
  }
  int deleting = string_is(action, "delete") || string_is(action, "purge");
  if (!deleting && !string_is(action, "move") && !string_is(action, "copy") &&
      !string_is(action, "restore")) {
    record_result(job, file_error("invalid-request", "Unknown file task"));
    return;
  }
  zx_value stat = task_request(task, "stat");
  if (!succeeded(stat)) {
    record_result(job, stat);
    return;
  }
  zx_value entry = get_field(stat, "entry");
  put_field(frame, "entry", entry);
  zx_value replace = get_field(task, "replace");
  if (!deleting && zxv_truth(replace)) {
    zx_value existing = filesystem_request(path_request("stat", dest));
    if (!succeeded(existing)) {
      record_result(job, existing);
      return;
    }
    zx_value old = get_field(existing, "entry");
    if (!string_is(get_field(entry, "kind"), "file") ||
        !string_is(get_field(old, "kind"), "file") ||
        zxv_truth(get_field(old, "link")) || zxv_truth(get_field(entry, "link")) ||
        zxv_equal(get_field(old, "id"), get_field(entry, "id")) ||
        !zxv_equal(get_field(old, "revision"), replace)) {
      record_result(
          job, file_error("conflict", "Expected a different unchanged regular file"));
      return;
    }
    if (string_is(action, "restore")) {
      if (!zxv_equal(get_field(entry, "revision"), get_field(task, "expected"))) {
        record_result(job, file_error("conflict", "Expected the unchanged Trash item"));
        return;
      }
      zx_value info = task_request(task, "trashInfo");
      if (!succeeded(info)) {
        record_result(job, info);
        return;
      }
      zx_value restore;
      if (!preserve_target(job, task, &restore)) {
        return;
      }
      zx_value result = task_request(task, "restore");
      complete_frame(job, frame, finish_replacement(job, restore, result));
      return;
    }
    if (string_is(action, "move")) {
      put_field(frame, "removeSource", zxv_boolean(1));
    }
  } else if (!deleting) {
    zx_value check = task_request(task, "checkDestination");
    if (!succeeded(check)) {
      record_result(job, check);
      return;
    }
    if (string_is(action, "move")) {
      zx_value moved = task_request(task, "rename");
      if (succeeded(moved) || !string_is(get_field(moved, "error"), "cross-device")) {
        complete_frame(job, frame, moved);
        return;
      }
      put_field(frame, "removeSource", zxv_boolean(1));
    }
  }
  if (string_is(get_field(entry, "kind"), "directory")) {
    if (!deleting) {
      zx_value made = filesystem_request(path_request("mkdir", dest));
      if (!succeeded(made)) {
        record_result(job, made);
        return;
      }
      put_field(frame, "created", get_field(get_field(made, "entry"), "id"));
      increment(job, "committed", 1);
    }
    accept_page(job, frame, task_request(task, "list"));
    return;
  }
  if (deleting) {
    complete_frame(job, frame, stat);
    return;
  }
  if (zxv_truth(get_field(entry, "link"))) {
    complete_frame(job, frame, task_request(task, "copyLink"));
    return;
  }
  if (!string_is(get_field(entry, "kind"), "file")) {
    record_result(job,
                  file_error("unsupported",
                             "Only files, folders and symbolic links can be copied"));
    return;
  }
  zx_value open = path_request("openRead", path);
  put_field(open, "expected", get_field(entry, "revision"));
  zx_value reader = filesystem_request(open);
  if (!succeeded(reader)) {
    record_result(job, reader);
    return;
  }
  put_field(frame, "reader", get_field(reader, "handle"));
  zx_value write_request = path_request("openWrite", dest);
  if (zxv_truth(replace)) {
    put_field(write_request, "expected", replace);
  } else if (zxv_equal(get_field(task, "direct"), zxv_boolean(1))) {
    put_field(write_request, "direct", zxv_boolean(1));
  }
  zx_value writer = filesystem_request(write_request);
  if (!succeeded(writer)) {
    record_result(job, writer);
    return;
  }
  put_field(frame, "writer", get_field(writer, "handle"));
}

zx_value start_file_job(zx_value tasks) {
  zx_value job = zxv_object();
  put_field(job, "id", zxv_number(++next_job_id));
  put_field(job, "tasks", tasks);
  put_field(job, "status", zxv_string(zxv_length(tasks) ? "running" : "done"));
  put_field(job, "results", zxv_array());
  put_field(job, "inverse", zxv_array());
  put_field(job, "total", zxv_number(zxv_length(tasks)));
  put_field(job, "before", zxv_number(0));
  put_field(job, "committed", zxv_number(0));
  put_field(job, "completed", zxv_number(0));
  put_field(job, "failed", zxv_number(0));
  put_field(job, "bytes", zxv_number(0));
  put_field(job, "verifiedBytes", zxv_number(0));
  return job;
}

zx_value step_file_job(zx_value job, double steps) {
  if (steps > 128) {
    steps = 128;
  }
  for (int i = 0; i < steps && string_is(get_field(job, "status"), "running"); i++) {
    zx_value frame = get_field(job, "frame");
    if (!zxv_truth(frame)) {
      zx_value task = zxv_get(get_field(job, "tasks"),
                              zxv_number(zxv_length(get_field(job, "results"))));
      frame = new_frame(task, zxv_undefined());
      put_field(job, "frame", frame);
    }
    if (zxv_truth(get_field(frame, "reader"))) {
      transfer_chunk(job, frame);
    } else if (zxv_is_array(get_field(frame, "entries"))) {
      next_child(job, frame);
    } else {
      begin_frame(job, frame);
    }
  }
  return job;
}

zx_value cancel_file_job(zx_value job) {
  if (string_is(get_field(job, "status"), "running")) {
    while (zxv_length(get_field(job, "results")) <
           zxv_as_number(get_field(job, "total"))) {
      record_result(job, file_error("cancelled", "Operation cancelled"));
    }
    put_field(job, "status", zxv_string("cancelled"));
  }
  return job;
}

zx_value reverse_file_job(zx_value job) {
  zx_value tasks = zxv_array();
  zx_value inverse = get_field(job, "inverse");
  if (!string_is(get_field(job, "status"), "running")) {
    for (int i = (int)zxv_length(inverse) - 1; i >= 0; i--) {
      append_value(tasks, zxv_get(inverse, zxv_number(i)));
    }
  }
  return start_file_job(tasks);
}
