import {
  openDirectory,
  tickDirectory,
  closeDirectory
} from "ziran/namespace/directory";
import { filesystem } from "ziran/namespace/filesystem";
const folder = openDirectory("/a", { watch: true });
if (!folder.watchError) throw new Error("Expected watch quota error");
if (folder.error || folder.entries.length) throw new Error("Expected empty folder");
tickDirectory(folder, 0);
if (!filesystem({ action: "mkdir", path: "/a/child" }).ok) throw new Error("mkdir");
if (tickDirectory(folder, 50)) throw new Error("Polled too soon");
if (!tickDirectory(folder, 1600) || folder.entries[0].name !== "child")
  throw new Error("Missed folder addition");
closeDirectory(folder);
