import type { FileTask, FileJob } from "./operations";

export declare function start_file_job(tasks: FileTask[]): FileJob;

export declare function step_file_job(job: FileJob, steps: number): FileJob;

export declare function cancel_file_job(job: FileJob): FileJob;

export declare function reverse_file_job(job: FileJob): FileJob;
