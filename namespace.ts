import { parseJson } from "ziran";
import { service } from "ziran/host";

export type NamespaceRequest =
  | { op: "pwd" }
  | { op: "list"; path?: string }
  | { op: "cd" | "read" | "mkdir" | "remove"; path: string }
  | { op: "write"; path: string; text: string; append?: boolean };

export type NamespaceEntry = {
  name: string;
  kind: "file" | "directory" | "other";
  size: number;
};

export type NamespaceResult =
  | { ok: true; cwd?: string; entries?: NamespaceEntry[]; text?: string }
  | { ok: false; error: string; message: string };

const invoke = service("namespace");

export function namespaceRequest(request: NamespaceRequest): NamespaceResult {
  const reply = invoke(JSON.stringify(request));
  if (reply === undefined) {
    return { ok: false, error: "unavailable", message: "Namespace is unavailable" };
  }
  const parsed = parseJson(reply);
  const value = parsed.value;
  if (
    parsed.ok &&
    typeof value === "object" &&
    value !== null &&
    !Array.isArray(value)
  ) {
    const result = value as NamespaceResult;
    if (
      result.ok === true ||
      (result.ok === false &&
        typeof result.error === "string" &&
        typeof result.message === "string")
    ) {
      return result;
    }
  }
  return { ok: false, error: "protocol", message: "Invalid namespace reply" };
}
