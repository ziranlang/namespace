import { filesystem } from "ziran/namespace/filesystem";

function watch(path: string): number {
  const result = filesystem({ action: "watch", path });
  if (!result.ok || !result.handle) throw new Error(JSON.stringify(result));
  return result.handle;
}
function poll(handle: number, changed: boolean, detached = false): void {
  const event = filesystem({ action: "poll", handle });
  if (!event.ok || event.changed !== changed || event.detached !== detached)
    throw new Error(JSON.stringify(event));
}
const handles: number[] = [];
for (let i = 0; i < 256; i++) handles.push(watch("/a"));
const b = watch("/b");
if (!filesystem({ action: "mkdir", path: "/a/child" }).ok) throw new Error("mkdir");
poll(b, false);
for (const handle of handles) {
  poll(handle, true);
  poll(handle, false);
  if (handle !== handles[0]) filesystem({ action: "close", handle });
}
if (!filesystem({ action: "rename", path: "/a", destination: "/moved" }).ok)
  throw new Error("rename");
poll(handles[0], true, true);
filesystem({ action: "close", handle: handles[0] });
poll(b, false);
if (!filesystem({ action: "mkdir", path: "/b/child" }).ok) throw new Error("mkdir");
poll(b, true);
filesystem({ action: "close", handle: b });
const reopened = watch("/b");
poll(reopened, false);
filesystem({ action: "close", handle: reopened });
