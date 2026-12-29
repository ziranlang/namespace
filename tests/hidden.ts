import {
  openDirectory,
  tickDirectory,
  refreshDirectory,
  closeDirectory
} from "../directory";
import { filesystem } from "../filesystem";
for (const hidden of [false, true]) {
  const folder = openDirectory("/listing", { hidden });
  while (folder.loading) tickDirectory(folder, 0);
  const before = hidden ? 2 : 1;
  if (
    folder.error ||
    folder.hiddenCount !== before ||
    folder.entries.length !== (hidden ? 502 : 500)
  )
    throw JSON.stringify([
      folder.error,
      folder.hiddenCount,
      folder.entries.length,
      before
    ]);
  if (!filesystem({ action: "create", path: "/listing/.more" + before }).ok)
    throw "Create failed";
  refreshDirectory(folder);
  if (folder.loading && folder.hiddenCount !== before)
    throw "Published incomplete page";
  while (folder.loading) tickDirectory(folder, 0);
  if (
    folder.hiddenCount !== before + 1 ||
    folder.entries.length !== (hidden ? 503 : 500)
  )
    throw "Incorrect refreshed count";
  closeDirectory(folder);
}
console.log("Hidden counts passed");
