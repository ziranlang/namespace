import { filesystem } from "ziran/namespace/filesystem";
import { env } from "../../process/command";

let page = filesystem({ action: "list", path: "/" });
let count = 0;
let pages = 0;
while (page.ok && page.entries) {
  pages++;
  for (const item of page.entries) {
    const result = filesystem({ action: "stat", path: "/" + item.name });
    const size = item.link
      ? 6
      : item.name === "sparse" || item.name === "hole"
        ? 16777216
        : 0;
    const blocks = item.name.startsWith("empty-")
      ? 0
      : Number(env("ZX_BLOCKS_" + item.name));
    if (
      !result.ok ||
      !result.entry ||
      result.entry.size !== size ||
      item.size !== size ||
      result.entry.allocatedSize !== blocks * 512 ||
      item.allocatedSize !== blocks * 512
    ) {
      throw JSON.stringify({ item, result, size, blocks });
    }
    count++;
  }
  if (!page.cursor) {
    break;
  }
  page = filesystem({ action: "next", handle: page.cursor });
}
if (!page.ok || count !== 134 || pages < 2) {
  throw JSON.stringify(page);
}
console.log("Allocated and logical sizes passed for stat and paged listings");
