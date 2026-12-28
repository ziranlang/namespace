import { filesystem } from "ziran/namespace/filesystem";
const path = "/birth.txt";
const made = filesystem({ action: "create", path });
if (
  !made.ok ||
  !made.entry?.created ||
  Math.abs(made.entry.created - Date.now() / 1000) > 5
)
  throw JSON.stringify(made);
const before = made.entry;
const result = filesystem({
  action: "chmod",
  path,
  mode: 416,
  expected: before.revision
});
if (!result.ok || result.entry?.created !== before.created)
  throw JSON.stringify(result);
const listed = filesystem({ action: "list", path: "/" });
if (!listed.ok || listed.entries?.[0]?.created !== before.created)
  throw JSON.stringify(listed);
const item = filesystem({ action: "stat", path });
if (
  !item.ok ||
  item.entry?.created !== before.created ||
  item.entry?.revision !== result.entry?.revision
)
  throw JSON.stringify(item);
console.log("Birth time passed");
