addToLibrary({
  zx_namespace_web_memory_file__deps: ["$FS", "$MEMFS"],
  zx_namespace_web_memory_file(fd) {
    return FS.getStream(fd)?.node?.mount?.type === MEMFS ? 1 : 0;
  },
  zx_namespace_web_root__deps: ["$FS", "$UTF8ToString", "$stringToNewUTF8"],
  zx_namespace_web_root(appRoot) {
    const path = globalThis.ziranNamespaceRoot;
    if (path !== undefined) {
      if (typeof path !== "string" || !path || path.includes("\0")) {
        return 0;
      }
      return stringToNewUTF8(path);
    }
    const directory = UTF8ToString(appRoot);
    FS.mkdirTree(directory);
    return stringToNewUTF8(directory);
  }
});
