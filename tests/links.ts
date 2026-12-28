import { filesystem } from "ziran/namespace/filesystem";

function check(path: string, target: string): void {
  const link = filesystem({ action: "stat", path });
  if (!link.ok || !link.entry || !link.entry.link) {
    throw new Error("Missing link: " + path);
  }
  const result = filesystem({
    action: "linkTarget",
    path,
    expected: link.entry.revision
  });
  if (!target) {
    if (result.ok) {
      throw new Error("Unexpected resolution: " + path);
    }
    return;
  }
  if (!result.ok || !result.entry || result.entry.link || result.path !== target) {
    throw new Error("Wrong target: " + path + JSON.stringify(result));
  }
  if (filesystem({ action: "linkTarget", path, expected: "stale" }).ok) {
    throw new Error("Stale link accepted");
  }
  if (filesystem({ action: "list", path }).ok) {
    throw new Error("Ordinary listing followed link");
  }
}

check("/dir/relative", "/file.txt");
check("/folder", "/dir/nested");
check("/chain", "/dir/test");
check("/top", "/");
check("/loop", "");
check("/missing", "");
check("/outside", "");
check("/bad", "");
console.log("link resolution passed");
