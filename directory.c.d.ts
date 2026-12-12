import type { Directory, DirectoryOptions } from "./directory";
import type { FileEntry } from "./filesystem";

export declare function directory_open(
  path: string,
  options: DirectoryOptions
): Directory;

export declare function directory_tick(directory: Directory, time: number): boolean;

export declare function directory_refresh(directory: Directory): void;

export declare function directory_close(directory: Directory): void;

export declare function directory_sort(
  entries: FileEntry[],
  options: DirectoryOptions
): FileEntry[];
