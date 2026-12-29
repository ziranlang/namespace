// Run with a private empty ZX_NAMESPACE_ROOT. Decimal 416 corresponds to 0640.
import { filesystem } from "ziran/namespace/filesystem";

function check(path: string, folder: boolean): void {
  const created = filesystem({ action: folder ? "mkdir" : "create", path });
  if (!created.ok || !created.entry) {
    throw new Error("create failed");
  }
  const root = filesystem({ action: "stat", path: "/" });
  if (!root.ok || !root.entry?.device || root.entry.device !== created.entry.device) {
    throw new Error("Missing or inconsistent filesystem identifier");
  }
  const expected = created.entry.revision;
  const mode = folder ? 488 : 416;
  for (const invalid of [-1, 512, 1.5]) {
    if (filesystem({ action: "chmod", path, mode: invalid, expected }).ok) {
      throw new Error("invalid mode accepted");
    }
  }
  if (filesystem({ action: "chmod", path, mode, expected: "stale" }).ok) {
    throw new Error("stale entry changed");
  }
  const changed = filesystem({ action: "chmod", path, mode, expected });
  if (!changed.ok || !changed.entry || changed.entry.mode !== mode) {
    throw new Error("incorrect permission response");
  }
  const after = filesystem({ action: "stat", path });
  if (
    !after.ok ||
    !after.entry ||
    after.entry.mode !== mode ||
    after.entry.device !== created.entry.device
  ) {
    throw new Error("stat failed");
  }
}

check("/document", false);
check("/folder", true);
console.log("permissions passed");

import {
  startFileJob,
  stepFileJob,
  reverseFileJob,
  cancelFileJob
} from "ziran/namespace/operations";

function inspect(path: string, mode: number) {
  const result = filesystem({ action: "stat", path });
  if (
    !result.ok ||
    !result.entry ||
    result.entry.mode !== mode ||
    typeof result.entry.uid !== "number" ||
    typeof result.entry.gid !== "number" ||
    !result.entry.links
  ) {
    throw new Error("Bad metadata: " + path);
  }
  return result.entry.revision;
}

const tree = "/tree";
const task = {
  action: "chmod" as const,
  path: tree,
  expected: inspect(tree, 448),
  mode: 488,
  fileMode: 416
};
const done = stepFileJob(startFileJob([task]), 128);
if (done.committed !== 3 || done.inverse.length !== 3) {
  throw new Error(JSON.stringify(done.results));
}
inspect(tree, 488);
inspect("/tree/child", 488);
inspect("/tree/child/.file", 416);
inspect("/outside", 384);
const undo = stepFileJob(reverseFileJob(done), 128);
if (undo.status !== "done") {
  throw new Error("undo failed");
}
inspect(tree, 448);
inspect("/tree/child/.file", 384);
if (stepFileJob(startFileJob([task]), 128).status !== "failed") {
  throw new Error("stale chmod accepted");
}
const partial = startFileJob([{ ...task, expected: inspect(tree, 448) }]);
for (let i = 0; i < 30 && !partial.committed; i++) {
  stepFileJob(partial, 1);
}
cancelFileJob(partial);
if (partial.inverse.length !== 1) {
  throw new Error("cancel lost undo");
}
stepFileJob(reverseFileJob(partial), 128);
inspect("/tree/child/.file", 384);
console.log("recursive permissions passed");
const groups = filesystem({ action: "groups" });
const owned = filesystem({ action: "stat", path: "/document" });
if (
  !groups.ok ||
  !groups.groups?.length ||
  !owned.ok ||
  !owned.entry ||
  owned.entry.gid === undefined
) {
  throw "Missing ownership";
}
const original = owned.entry;
const gid = groups.groups[groups.groups.length - 1].gid;
for (const invalid of [-1, 4294967295, 1.5]) {
  if (
    filesystem({
      action: "chgrp",
      path: "/document",
      gid: invalid,
      expected: original.revision
    }).ok
  ) {
    throw "Invalid group accepted";
  }
}
const change = {
  action: "chgrp" as const,
  path: "/document",
  gid,
  expected: original.revision
};
if (filesystem({ ...change, expected: original.id }).ok) {
  throw "Expected a full revision";
}
const changed = stepFileJob(startFileJob([change]), 16);
const after = filesystem({ action: "stat", path: "/document" });
if (!after.ok || after.entry?.gid !== gid || changed.inverse.length !== 1) {
  throw JSON.stringify(changed.results);
}
if (stepFileJob(startFileJob([change]), 16).status !== "failed") {
  throw "Stale group accepted";
}
const restored = stepFileJob(reverseFileJob(changed), 16);
const result = filesystem({ action: "stat", path: "/document" });
if (restored.status !== "done" || !result.ok || result.entry?.gid !== original.gid) {
  throw "Group undo failed";
}
console.log("Group change and undo passed", original.owner, original.group, gid);
