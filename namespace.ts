import { native, service } from "ziran";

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
const requestNamespace: (
  transport: (request: string) => string | undefined,
  request: NamespaceRequest
) => NamespaceResult = native("namespace.request");

export function namespaceRequest(request: NamespaceRequest): NamespaceResult {
  return requestNamespace(invoke, request);
}
