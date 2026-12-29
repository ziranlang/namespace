import { filesystem } from "ziran/namespace/filesystem";
import {
  startFileJob,
  stepFileJob,
  cancelFileJob,
  reverseFileJob
} from "ziran/namespace/operations";
import type { FileJob } from "ziran/namespace/operations";

function check(path: string, expected: string): void {
  const result = filesystem({ action: "text", path });
  if (!result.ok || result.text !== expected) {
    throw new Error("Incorrect content " + path);
  }
}

function revision(path: string): string {
  const result = filesystem({ action: "stat", path });
  if (!result.ok || !result.entry) {
    throw new Error("Missing " + path);
  }
  return result.entry.revision;
}

function finish(job: FileJob): FileJob {
  const end = stepFileJob(job, 128);
  if (end.status !== "done") {
    throw new Error("Failed job " + JSON.stringify(end.results));
  }
  return end;
}

const path = "/source";
const destination = "/original";
const replace = revision(destination);
const task = { action: "copy" as const, path, destination, replace };
const staged = stepFileJob(startFileJob([task]), 2);
check(destination, "old");
cancelFileJob(staged);
check(destination, "old");
if (
  stepFileJob(startFileJob([{ ...task, replace: "stale" }]), 128).status !== "failed"
) {
  throw new Error("Stale replace");
}
check(destination, "old");
const done = finish(startFileJob([task]));
check(destination, "new");
check(path, "new");
const undo = finish(reverseFileJob(done));
check(destination, "old");
const redo = finish(reverseFileJob(undo));
check(destination, "new");
finish(reverseFileJob(redo));
const move = finish(
  startFileJob([{ action: "move", path, destination, replace: revision(destination) }])
);
check(destination, "new");
if (filesystem({ action: "stat", path }).ok) {
  throw new Error("Move retained source");
}
finish(reverseFileJob(move));
check(path, "new");
check(destination, "old");
const racing = stepFileJob(
  startFileJob([{ ...task, replace: revision(destination) }]),
  2
);
const changed = filesystem({
  action: "chmod",
  path: destination,
  mode: 384,
  expected: revision(destination)
});
if (!changed.ok || stepFileJob(racing, 128).status !== "failed") {
  throw new Error("Concurrent destination change lost");
}
check(destination, "old");
const rollback = stepFileJob(
  startFileJob([{ ...task, replace: revision(destination) }]),
  2
);
const sourceChanged = filesystem({
  action: "chmod",
  path,
  mode: 384,
  expected: revision(path)
});
if (!sourceChanged.ok || stepFileJob(rollback, 128).status !== "failed") {
  throw new Error("Changed source committed");
}
check(destination, "old");
console.log("replace passed");

finish(
  startFileJob([
    { action: "mkdir", path: "/merge" },
    { action: "create", path: "/merge/.child" }
  ])
);
const folder = filesystem({ action: "stat", path: "/merge" });
if (!folder.ok || !folder.entry) {
  throw new Error("No merge folder");
}
const prune = {
  action: "trash" as const,
  path: "/merge",
  expected: folder.entry.id,
  emptyOnly: true
};
const retained = finish(startFileJob([prune]));
if (retained.committed || retained.inverse.length) {
  throw new Error("Nonempty folder lost");
}
revision("/merge/.child");
const merged = finish(
  startFileJob([
    { action: "move", path: "/merge/.child", destination: "/child" },
    prune
  ])
);
if (filesystem({ action: "stat", path: "/merge" }).ok) {
  throw new Error("Empty folder remains");
}
const restored = finish(reverseFileJob(merged));
revision("/merge/.child");
finish(reverseFileJob(restored));
revision("/child");
if (filesystem({ action: "stat", path: "/merge" }).ok) {
  throw new Error("Redo retained folder");
}
console.log("merge cleanup passed");

const removed = finish(startFileJob([{ action: "trash", path: "/source" }]));
const trashed = removed.results[0].destination;
if (!trashed) {
  throw new Error("Missing Trash location");
}
const recover = {
  action: "restore" as const,
  path: trashed,
  expected: revision(trashed)
};
for (const destination of ["/original", trashed + ".other", "/missing/file"]) {
  if (filesystem({ ...recover, destination }).ok) {
    throw new Error("Invalid restore destination accepted");
  }
  const info = filesystem({ action: "trashInfo", path: trashed });
  if (!info.ok || info.path !== "/source") {
    throw new Error("Failed restore changed metadata");
  }
}
check("/original", "old");
const alternate = "/merge/Renamed file";
if (!filesystem({ action: "mkdir", path: "/merge" }).ok) {
  throw new Error("Missing test directory");
}
if (filesystem({ ...recover, destination: alternate, expected: "stale" }).ok) {
  throw new Error("Accepted stale restore");
}
const recovered = finish(startFileJob([{ ...recover, destination: alternate }]));
if (
  recovered.results[0].destination !== alternate ||
  filesystem({ action: "stat", path: trashed }).ok
) {
  throw new Error("Wrong restored location");
}
check(alternate, "new");
const undone = finish(reverseFileJob(recovered));
if (filesystem({ action: "stat", path: alternate }).ok) {
  throw new Error("Undo failed");
}
finish(reverseFileJob(undone));
check(alternate, "new");
console.log("Alternate restore passed");

const again = finish(startFileJob([{ action: "trash", path: alternate }]));
const key = again.results[0].destination;
if (!key) {
  throw new Error("Missing Trash key");
}
const replacement = {
  action: "restore" as const,
  path: key,
  expected: revision(key),
  destination,
  replace: revision(destination)
};
for (const invalid of [
  { ...replacement, expected: "stale" },
  { ...replacement, replace: "stale" },
  { ...replacement, path: "/child", expected: revision("/child") }
]) {
  if (stepFileJob(startFileJob([invalid]), 128).status !== "failed") {
    throw new Error("Invalid replacement accepted");
  }
  check(destination, "old");
  check(key, "new");
}
const replaced = finish(startFileJob([replacement]));
check(destination, "new");
const previous = finish(reverseFileJob(replaced));
check(destination, "old");
finish(reverseFileJob(previous));
check(destination, "new");
console.log("Restore replacement passed");

const tree = finish(
  startFileJob([
    { action: "mkdir", path: "/tree", emptyOnly: true },
    { action: "mkdir", path: "/tree/branch", emptyOnly: true },
    { action: "create", path: "/tree/branch/leaf" }
  ])
);
const removedTree = finish(reverseFileJob(tree));
if (filesystem({ action: "stat", path: "/tree" }).ok) {
  throw new Error("Empty ancestors retained");
}
const back = finish(reverseFileJob(removedTree));
revision("/tree/branch/leaf");
finish(startFileJob([{ action: "create", path: "/tree/branch/unrelated" }]));
finish(reverseFileJob(back));
revision("/tree/branch/unrelated");
if (filesystem({ action: "stat", path: "/tree/branch/leaf" }).ok) {
  throw new Error("Undo left original leaf");
}
console.log("Guarded ancestor undo passed");
