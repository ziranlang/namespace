# Filesystem namespace source review

The namespace exposes seven filesystem operations through a JSON-string service. The embedding user selects a real directory. The provider holds its descriptor and tracks virtual working directory separately for each ZX runtime. The review covers the native provider, C embedding interface, TypeScript adapter, service descriptor and package manifest.

The provider normalizes components under `/`, opens each directory component relative to a descriptor with `O_NOFOLLOW`, and verifies regular files before and after opening. It rejects embedded NUL in paths and unmatched UTF-16 surrogates at the service boundary, round-trips filesystem text and names through UTF-8, and limits paths, file reads and writes, and directory listings. The local native fixture exercised real create, list, append, read and removal, rooted `..` traversal, final symlink refusal, invalid file encoding and oversized reads. The hosted Taiji test also exercised directory-symlink refusal, task cwd inheritance, persistence between invocations, and a failed app load followed by recovery.

## Open findings

| ID | Severity | Finding |
| --- | --- | --- |
| NS-1 | Medium | An embedding user can expose external data through hard links or mount points. A privileged or cooperating outside process can also rename an already-open directory while a request uses its descriptor. Configure a root with appropriate ownership, mounts and writer permissions. The namespace supplies virtual paths inside the host process. |
| NS-2 | Low | Writers using the same provider coordinate through advisory directory locks. Outside writers and readers can still observe or interfere with an in-place append. Rollback after a short append write is best-effort. The replacement path syncs the staged file but leaves crash recovery of the directory entry to the filesystem. |
| NS-3 | Low | Limits apply per call. A runtime can still consume its process budget through repeated calls, and directory names that fail UTF-8 conversion prevent a complete listing. |

The provider contains no cryptographic operations. The review evaluates this source revision and its observed local behavior.

- [Linux `flock(2)` documentation](https://man7.org/linux/man-pages/man2/flock.2.html)
- [Linux man-pages reference for `openat`](https://www.kernel.org/pub/linux/docs/man-pages/book/man-pages-6.17.pdf#page=573)

Source follow-up at `fe472e2`. Compared namespace.ts with its prior reviewed
fingerprint. The only source change is the import of fixed host or UI
bindings from the canonical core. The called binding, arguments, and
provider implementations are identical.

## Follow-up 2026-12-10

Source baseline `6169e6a`. The typed C client serializes the caller request through the existing namespace transport. The descriptor registers a typed binding without installing a filesystem root. The POSIX provider still checks the bounded request and resolves each path inside the configured namespace. The client checks the top-level reply and preserves its fields.

Local checks exercised real private filesystem operations and Lua on Linux, compared 12 browser requests and replies, and linked the POSIX provider and typed client in both Android ARM ABIs.

NS-4 remains open at low severity. The client requires an object and a boolean ok field. It requires string error and message fields on failure. Successful cwd, entries and text fields pass through without independent validation, as in the previous adapter. Keep the namespace transport connected to a provider that implements the typed response contract.

The manifest follow-up at `50498b40b681` verified the description edit.
All other manifest fields and reviewed source fingerprints matched.
