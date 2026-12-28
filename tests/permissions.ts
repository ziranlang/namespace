// Run with a private empty ZX_NAMESPACE_ROOT. Decimal 416 corresponds to 0640.
import { filesystem } from "ziran/namespace/filesystem";

function check(path: string, folder: boolean): void {
  const created = filesystem({ action: folder ? "mkdir" : "create", path });
  if (!created.ok || !created.entry) {
    throw new Error("create failed");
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
  if (!after.ok || !after.entry || after.entry.mode !== mode) {
    throw new Error("stat failed");
  }
}

check("/document", false);
check("/folder", true);
console.log("permissions passed");
