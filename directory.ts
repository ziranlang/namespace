import type { FileEntry } from "./filesystem";
import {
  directory_open,
  directory_tick,
  directory_refresh,
  directory_close,
  directory_sort
} from "./directory.c";
import "./filesystem.c";
import "./client.c";

export type DirectoryOptions = {
  hidden?: boolean;
  sort?: "name" | "size" | "modified" | "type";
  reverse?: boolean;
  watch?: boolean;
};
export type Directory = {
  path: string;
  generation: number;
  version: number;
  entries: FileEntry[];
  hiddenCount: number;
  loading: boolean;
  error: string;
  watchError: string;
  closed: boolean;
};
export const openDirectory = directory_open as (
  path: string,
  options: DirectoryOptions
) => Directory;
export const tickDirectory = directory_tick as (
  directory: Directory,
  milliseconds: number
) => boolean;
export const refreshDirectory = directory_refresh as (directory: Directory) => void;
export const closeDirectory = directory_close as (directory: Directory) => void;
export const sortFiles = directory_sort as (
  entries: FileEntry[],
  options: DirectoryOptions
) => FileEntry[];
