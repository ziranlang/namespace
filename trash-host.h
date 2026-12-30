/* Desktop Trash is the XDG home Trash for a system namespace. A restricted
 * root has its own per-user Trash. Neither may reach outside that root. */
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
typedef struct {
  int files, info, system;
  char base[PATH_LIMIT];
  char path[PATH_LIMIT];
} FsTrash;

static int trash_directory(int parent_fd, const char *name, int private_dir) {
  if (mkdirat(parent_fd, name, 0700) && errno != EEXIST) {
    return -1;
  }
  int fd = openat(parent_fd, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  if (fd < 0) {
    return -1;
  }
  struct stat st;
  if (fstat(fd, &st)) {
    return close_after(fd, -1);
  }
  if (private_dir && (st.st_uid != geteuid() || (st.st_mode & 0022))) {
    errno = EACCES;
    return close_after(fd, -1);
  }
  return fd;
}

static int trash_open(ZxNamespace *space, FsTrash *trash) {
  struct stat host, root;
  if (stat("/", &host) || fstat(space->root, &root)) {
    return errno;
  }
  trash->system = host.st_dev == root.st_dev && host.st_ino == root.st_ino;
  int size;
  if (trash->system) {
    const char *data = getenv("XDG_DATA_HOME");
    const char *home = getenv("HOME");
    if (data && *data == '/') {
      size = snprintf(trash->base, PATH_LIMIT, "%s/Trash", data);
    } else if (home && *home == '/') {
      size = snprintf(trash->base, PATH_LIMIT, "%s/.local/share/Trash", home);
    } else {
      return ENODEV;
    }
  } else {
    size = snprintf(trash->base, PATH_LIMIT, "/.Trash-%lu", (unsigned long)geteuid());
  }
  if (size < 0 || size + 270 >= PATH_LIMIT) {
    return ENAMETOOLONG;
  }
  strcpy(trash->path, trash->base);
  strcat(trash->path, "/files");
  char parts[PATH_LIMIT];
  strcpy(parts, trash->base);
  int at = directory(space, "/");
  if (at < 0) {
    return errno;
  }
  char *rest = parts + 1, *name;
  while ((name = strsep(&rest, "/"))) {
    if (!*name) {
      continue;
    }
    if (!strcmp(name, ".") || !strcmp(name, "..")) {
      close(at);
      return EINVAL;
    }
    int next = trash_directory(at, name, !rest);
    close_after(at, next);
    if (next < 0) {
      return errno;
    }
    at = next;
  }
  trash->files = trash_directory(at, "files", 1);
  if (trash->files < 0) {
    int error = errno;
    close(at);
    return error;
  }
  trash->info = trash_directory(at, "info", 1);
  close_after(at, trash->info);
  if (trash->info < 0) {
    int error = errno;
    close(trash->files);
    return error;
  }
  return 0;
}

static int trash_record(int fd, const char *path) {
  static const char hex[] = "0123456789ABCDEF";
  char data[3 * PATH_LIMIT + 96] = "[Trash Info]\nPath=";
  size_t used = strlen(data);
  for (const unsigned char *p = (const unsigned char *)path; *p; p++) {
    if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
        (*p >= '0' && *p <= '9') || strchr("/-_.~", *p)) {
      data[used++] = (char)*p;
    } else {
      data[used++] = '%';
      data[used++] = hex[*p >> 4];
      data[used++] = hex[*p & 15];
    }
  }
  time_t now = time(NULL);
  struct tm local;
  if (!localtime_r(&now, &local)) {
    return EINVAL;
  }
  size_t n = strftime(data + used, sizeof data - used,
                      "\nDeletionDate=%Y-%m-%dT%H:%M:%S\n", &local);
  if (!n) {
    return EINVAL;
  }
  if (write_all(fd, data, used + n) || sync_file(fd)) {
    return errno;
  }
  return 0;
}

static int trash_original(FsTrash *trash, const char *info, char *path,
                          time_t *deleted) {
  int fd = regular(trash->info, info, O_RDONLY);
  if (fd < 0) {
    return errno;
  }
  char data[3 * PATH_LIMIT + 1024];
  ssize_t n = read(fd, data, sizeof data - 1);
  close_after(fd, 0);
  if (n < 0) {
    return errno;
  }
  data[n] = 0;
  // Missing or malformed optional timestamps must not prevent restoration.
  const char *date = strstr(data, "\nDeletionDate=");
  if (date) {
    date += sizeof "\nDeletionDate=" - 1;
    struct tm local = {.tm_isdst = -1};
    const char *end = strptime(date, "%Y-%m-%dT%H:%M:%S", &local);
    if (end && end - date == 19 && (!*end || *end == '\n' || *end == '\r')) {
      time_t stamp = mktime(&local);
      char check[32];
      if (stamp != (time_t)-1 &&
          strftime(check, sizeof check, "%Y-%m-%dT%H:%M:%S", &local) == 19 &&
          !memcmp(date, check, 19)) {
        *deleted = stamp;
      }
    }
  }
  char *rest = data;
  if (strcmp(strsep(&rest, "\n"), "[Trash Info]")) {
    return EINVAL;
  }
  char *line;
  while ((line = strsep(&rest, "\n"))) {
    if (strncmp(line, "Path=", 5)) {
      continue;
    }
    char *p = line + 5;
    if (!*p) {
      return EINVAL;
    }
    size_t used = 0;
    if (*p != '/') {
      if (trash->system) {
        used = (size_t)(strrchr(trash->base, '/') - trash->base);
        memcpy(path, trash->base, used);
      }
      path[used++] = '/';
    } else if (!trash->system) {
      return EINVAL;
    }
    while (*p) {
      unsigned char c = *p++;
      if (c == '%') {
        if (fs_hex(p[0]) < 0 || fs_hex(p[1]) < 0) {
          return EINVAL;
        }
        c = (unsigned char)(fs_hex(p[0]) * 16 + fs_hex(p[1]));
        p += 2;
      }
      if (!c || used >= PATH_LIMIT - 1) {
        return EINVAL;
      }
      path[used++] = (char)c;
    }
    path[used] = 0;
    for (const char *part = path + 1; *part;) {
      size_t size = strcspn(part, "/");
      if (!size || (size == 1 && *part == '.') ||
          (size == 2 && !memcmp(part, "..", 2))) {
        return EINVAL;
      }
      part += size + (part[size] == '/');
    }
    return used > 1 ? 0 : EINVAL;
  }
  return EINVAL;
}

static int inside_trash(const FsTrash *trash, const char *path) {
  size_t base = strlen(trash->base);
  return !strncmp(path, trash->base, base) && (!path[base] || path[base] == '/');
}

static ZxValue trash_move(ZxRuntime *r, ZxNamespace *space, FsTrash *trash,
                          const char *path, int fd, const char *name) {
  if (inside_trash(trash, path)) {
    return system_error(r, EPERM);
  }
  char key[246], info[256], destination[PATH_LIMIT];
  for (int attempt = 0; attempt < 128; attempt++) {
    if (!attempt && strlen(name) < sizeof key) {
      strcpy(key, name);
    } else {
      snprintf(key, sizeof key, "%.190s.%ld.%u", name, (long)getpid(),
               ++space->temporary);
    }
    snprintf(info, sizeof info, "%s.trashinfo", key);
    int metadata =
        openat(trash->info, info, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (metadata < 0 && errno == EEXIST) {
      continue;
    }
    if (metadata < 0) {
      return system_error(r, errno);
    }
    int error = trash_record(metadata, path + !trash->system);
    if (close(metadata) && !error) {
      error = errno;
    }
    if (!error && fs_rename(fd, name, trash->files, key)) {
      error = errno;
    }
    if (!error) {
      strcpy(destination, trash->path);
      strcat(destination, "/");
      strcat(destination, key);
      return outcome(r, "path", fs_display(r, destination));
    }
    unlinkat(trash->info, info, 0);
    if (error != EEXIST) {
      return system_error(r, error);
    }
  }
  return system_error(r, EEXIST);
}

static ZxValue trash_action(ZxRuntime *r, ZxNamespace *space, FsTrash *trash,
                            ZxValue req, const char *action, const char *path, int fd,
                            const char *name) {
  if (!strcmp(action, "trashPath")) {
    return outcome(r, "path", fs_display(r, trash->path));
  }
  if (!strcmp(action, "trash")) {
    return trash_move(r, space, trash, path, fd, name);
  }
  size_t prefix = strlen(trash->path);
  if (strncmp(path, trash->path, prefix) || path[prefix] != '/' ||
      strcmp(path + prefix + 1, name) || strlen(name) > 245) {
    return system_error(r, EINVAL);
  }
  char info[256], original[PATH_LIMIT];
  snprintf(info, sizeof info, "%s.trashinfo", name);
  if (!strcmp(action, "forget")) {
    struct stat st;
    if (!fstatat(trash->files, name, &st, AT_SYMLINK_NOFOLLOW) || errno != ENOENT) {
      return system_error(r, EBUSY);
    }
    if (unlinkat(trash->info, info, 0) && errno != ENOENT) {
      return system_error(r, errno);
    }
    return outcome(r, NULL, zx_void());
  }
  time_t deleted = (time_t)-1;
  int error = trash_original(trash, info, original, &deleted);
  if (error) {
    return failure(r, "trash-info", "Missing or invalid original location");
  }
  if (!strcmp(action, "restore")) {
    ZxValue destination = field(r, req, "destination");
    if (destination.type != ZX_VOID) {
      error = fs_path(r, space, destination, original);
      if (error) {
        return system_error(r, error);
      }
    }
    if (inside_trash(trash, original)) {
      return system_error(r, EPERM);
    }
    const char *dest;
    int target = parent(space, original, &dest);
    if (target < 0) {
      return system_error(r, errno);
    }
    if (fs_rename(fd, name, target, dest)) {
      error = errno;
    }
    close(target);
    if (error) {
      return system_error(r, error);
    }
    if (unlinkat(trash->info, info, 0)) {
      ZxValue reply = fs_reply(r);
      fs_set(r, reply, "path", fs_display(r, original));
      fs_set(r, reply, "warning",
             zx_utf8(r, "Restored, but the Trash record could not be removed"));
      return namespace_wire(r, reply);
    }
  }
  ZxValue reply = fs_reply(r);
  fs_set(r, reply, "path", fs_display(r, original));
  if (deleted != (time_t)-1) {
    fs_set(r, reply, "deleted", zx_number((double)deleted));
  }
  return namespace_wire(r, reply);
}
#endif

static ZxValue fs_trash(ZxRuntime *r, ZxNamespace *space, ZxValue req,
                        const char *action, const char *path, int fd,
                        const char *name) {
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
  FsTrash trash;
  int error = trash_open(space, &trash);
  if (error) {
    return system_error(r, error);
  }
  ZxValue reply = trash_action(r, space, &trash, req, action, path, fd, name);
  close(trash.files);
  close(trash.info);
  return reply;
#else
  (void)space;
  (void)req;
  (void)action;
  (void)path;
  (void)fd;
  (void)name;
  return system_error(r, ENOTSUP);
#endif
}
