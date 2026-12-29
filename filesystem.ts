import { filesystem_request } from "./filesystem.c";
import "./client.c";

export interface FileEntry {
  name: string;
  kind: "file" | "directory" | "other";
  link: boolean;
  id: string;
  device?: string;
  revision: string;
  size: number;
  allocatedSize?: number;
  owner?: string;
  group?: string;
  uid?: number;
  gid?: number;
  links?: number;
  accessed?: number;
  created?: number;
  changed?: number;
  modified: number;
  mode: number;
}

export type FileRequest =
  | { action: "groups" }
  | { action: "openWrite"; path: string; expected?: string; direct?: boolean }
  | { action: "restore"; path: string; expected?: string; destination?: string }
  | { action: "chgrp"; path: string; gid: number; expected: string }
  | { action: "chmod"; path: string; mode: number; expected: string }
  | { action: "trashPath" | "capabilities" }
  | {
      action:
        | "resolve"
        | "linkTarget"
        | "list"
        | "stat"
        | "watch"
        | "openRead"
        | "mkdir"
        | "create"
        | "unlink"
        | "trash"
        | "trashInfo"
        | "forget"
        | "text";
      path: string;
      expected?: string;
    }
  | {
      action: "rename" | "link" | "copyLink";
      path: string;
      destination: string;
      expected?: string;
    }
  | { action: "next" | "close" | "poll"; handle: number }
  | { action: "read"; handle: number; limit?: number }
  | { action: "write"; handle: number; bytes: number[] }
  | { action: "transfer" | "verify"; handle: number; target: number }
  | { action: "finish"; handle: number; source?: number };

export type FileResult =
  | { ok: false; error: string; message: string }
  | {
      ok: true;
      groups?: { gid: number; name?: string }[];
      entry?: FileEntry;
      path?: string;
      text?: string;
      warning?: string;
      deleted?: number;
      version?: number;
      watch?: boolean;
      trash?: boolean;
      pageSize?: number;
      chunkSize?: number;
      entries?: FileEntry[];
      cursor?: number;
      handle?: number;
      count?: number;
      id?: string;
      bytes?: number[];
      changed?: boolean;
      detached?: boolean;
      overflow?: boolean;
    };

export const filesystem = filesystem_request as (request: FileRequest) => FileResult;
