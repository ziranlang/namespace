/* Run with ZX_NAMESPACE_ROOT set to an empty directory. */
#include "../file.h"
#include <stdio.h>

#define CHECK(x)                                                                       \
  if (!(x)) {                                                                          \
    printf("file check failed at %d\n", __LINE__);                                     \
    return 1;                                                                          \
  }

int main(void) {
  static unsigned char bytes[150000];
  size_t size = 1;
  int count = 9;
  for (size_t i = 0; i < sizeof bytes; i++) {
    bytes[i] = (unsigned char)(i * 7 + (i >> 8));
  }
  CHECK(!ziran_file_read("/none.bin", &size) && errno == ENOENT && !size);
  CHECK(!ziran_file_names("/", ZIRAN_FILE_REGULAR, 10, &count) && !count);
  CHECK(ziran_file_write("/a.bin", bytes, sizeof bytes));
  CHECK(ziran_file_stat("/a.bin", &size) == ZIRAN_FILE_REGULAR && size == sizeof bytes);
  unsigned char *back = ziran_file_read("/a.bin", &size);
  CHECK(back && size == sizeof bytes && !memcmp(back, bytes, size) && !back[size]);
  free(back);
  /* A shorter replacement leaves nothing of the old file. */
  CHECK(ziran_file_write("/a.bin", "hi", 2) && ziran_file_write("/empty", "", 0));
  back = ziran_file_read("/a.bin", &size);
  CHECK(back && size == 2 && !strcmp((char *)back, "hi"));
  free(back);
  back = ziran_file_read("/empty", &size);
  CHECK(back && !size && !*back);
  free(back);
  CHECK(ziran_file_stat("/", &size) == ZIRAN_FILE_DIRECTORY);
  CHECK(!ziran_file_write("/none/b", "x", 1));
  char **names = ziran_file_names("/", ZIRAN_FILE_REGULAR, 10, &count);
  CHECK(names && count == 2 && !strcmp(names[0], "a.bin") &&
        !strcmp(names[1], "empty"));
  ziran_file_free_names(names, count);
  names = ziran_file_names("/", ZIRAN_FILE_REGULAR, 1, &count);
  CHECK(names && count == 1);
  ziran_file_free_names(names, count);
  puts("files passed");
  return 0;
}
