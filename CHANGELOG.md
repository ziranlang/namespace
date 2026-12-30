# Changelog

## Unreleased

- Finish web file writes without suspending on in-memory storage.

- Preserve binary files when reading through the web service bridge.
- Report allocated bytes on Linux and measure symbolic links without following them.
- Optionally show new files under their final names while copying. Replacements still use intermediate files.

- Restore to another path or explicitly replace an unchanged file with undo. Preserve new contents when undoing folder creation.
- Expose filesystem identifiers for device-aware copy scheduling.
- Share one Linux notification queue across watched folders, and retry after temporary quota errors.
- Optionally compare copied files with their sources before publishing them.
- Report the hidden file count with each directory listing, including filtered views.
