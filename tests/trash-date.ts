import { filesystem } from "ziran/namespace/filesystem";
const path = "/name with space";
const made = filesystem({ action: "create", path });
if (!made.ok) throw made.message;
const moved = filesystem({ action: "trash", path });
if (!moved.ok || !moved.path) throw "Trash failed";
const info = filesystem({ action: "trashInfo", path: moved.path });
if (
  !info.ok ||
  info.path !== path ||
  !info.deleted ||
  Math.abs(Date.now() / 1000 - info.deleted) > 5
)
  throw JSON.stringify(info);
const result = filesystem({ action: "restore", path: moved.path });
if (!result.ok || result.path !== path) throw "Restore failed";
console.log("Trash timestamp passed");
