import { filesystem } from "ziran/namespace/filesystem";
import { startFileJob, stepFileJob, cancelFileJob } from "ziran/namespace/operations";

const copy = startFileJob([
  { action: "copy", path: "/tree", destination: "/result", verify: true }
]);
stepFileJob(copy, 128);
if (
  copy.status !== "done" ||
  copy.bytes !== 148763 ||
  copy.verifiedBytes !== copy.bytes
) {
  throw new Error(JSON.stringify(copy.results));
}
const old = filesystem({ action: "stat", path: "/old" });
if (!old.ok || !old.entry) {
  throw new Error("Missing target");
}
const replace = startFileJob([
  {
    action: "copy",
    path: "/tree/payload",
    destination: "/old",
    verify: true,
    direct: true,
    replace: old.entry.revision
  }
]);
for (let i = 0; i < 20 && !replace.verifiedBytes; i++) {
  stepFileJob(replace, 1);
}
if (!replace.verifiedBytes || replace.verifiedBytes >= replace.bytes) {
  throw new Error("Expected partial verification");
}
cancelFileJob(replace);
const read = filesystem({ action: "openRead", path: "/source" });
const write = filesystem({ action: "openWrite", path: "/bad" });
if (!read.ok || !write.ok || !read.handle || !write.handle) {
  throw new Error("Missing handles");
}
const handle = write.handle;
if (!filesystem({ action: "write", handle, bytes: [97, 98, 100] }).ok) {
  throw new Error("Write failed");
}
const result = filesystem({ action: "verify", handle: read.handle, target: handle });
if (result.ok || result.error !== "verification") {
  throw new Error("Missed content mismatch");
}
if (filesystem({ action: "finish", handle, source: read.handle }).ok) {
  throw new Error("Published corrupt file");
}
filesystem({ action: "close", handle: read.handle });

const direct = {
  action: "copy" as const,
  path: "/tree/payload",
  destination: "/visible",
  direct: true,
  verify: true
};
const partial = stepFileJob(startFileJob([direct]), 2);
const visible = filesystem({ action: "stat", path: direct.destination });
if (!visible.ok || !visible.entry || visible.entry.size !== 65536) {
  throw new Error("Partial output not visible");
}
cancelFileJob(partial);
if (filesystem({ action: "stat", path: direct.destination }).ok) {
  throw new Error("Cancelled output remains");
}
const racing = stepFileJob(startFileJob([direct]), 2);
if (
  !filesystem({ action: "rename", path: direct.destination, destination: "/moved" })
    .ok ||
  !filesystem({ action: "create", path: direct.destination }).ok
) {
  throw new Error("Cannot simulate concurrent rename");
}
if (
  stepFileJob(racing, 128).status !== "failed" ||
  !filesystem({ action: "stat", path: direct.destination }).ok
) {
  throw new Error("Concurrent file lost");
}
const nested = stepFileJob(
  startFileJob([{ ...direct, path: "/tree", destination: "/direct" }]),
  128
);
if (nested.status !== "done" || nested.verifiedBytes !== copy.bytes) {
  throw new Error("Failed direct tree");
}
console.log("Direct copy passed");
