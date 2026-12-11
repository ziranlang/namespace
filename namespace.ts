import { namespace_request } from "./client.c";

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

export const namespaceRequest = namespace_request as (
  request: NamespaceRequest
) => NamespaceResult;
