import {
  start_file_job,
  step_file_job,
  cancel_file_job,
  reverse_file_job
} from "./operations.c";
import "./filesystem.c";
import "./client.c";

export type FileTask = {
  action:
    | "copy"
    | "move"
    | "rename"
    | "link"
    | "create"
    | "mkdir"
    | "chgrp"
    | "chmod"
    | "trash"
    | "restore"
    | "delete"
    | "purge";
  path: string;
  destination?: string;
  expected?: string;
  /** Revision of the regular destination file to preserve in Trash before commit. */
  replace?: string;
  /** Compare regular files with their staged copies before publication. */
  verify?: boolean;
  /** Trash a merged directory only if empty. Supply its stable ID as expected. */
  emptyOnly?: boolean;
  /** For chmod, specify the target mode and expected revision. */
  mode?: number;
  gid?: number;
  /** Supplying a file mode opts into postorder traversal of a directory. */
  fileMode?: number;
};
export type FileOutcome = {
  path: string;
  ok: boolean;
  destination?: string;
  error?: string;
  message?: string;
  committed: number;
};
export type FileJob = {
  id: number;
  status: "running" | "done" | "cancelled" | "partial" | "failed";
  bytes: number;
  verifiedBytes: number;
  committed: number;
  completed: number;
  failed: number;
  total: number;
  results: FileOutcome[];
  inverse: FileTask[];
};
export const startFileJob = start_file_job as (tasks: FileTask[]) => FileJob;
export const stepFileJob = step_file_job as (job: FileJob, steps: number) => FileJob;
export const cancelFileJob = cancel_file_job as (job: FileJob) => FileJob;
export const reverseFileJob = reverse_file_job as (job: FileJob) => FileJob;
