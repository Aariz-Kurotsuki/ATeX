# ATEX benchmarks

Measured as part of Milestone 7 (core freeze + hardening) on the primary
development machine, 2026-12-24.

## Environment

- Linux 7.3.8-zen1-1-zen, x86_64, GCC 16.2.1 (`-O2 -g`)
- Filesystem for temp benchmarks: tmpfs (`/tmp`) unless noted
- Native build: default (`-march=native`, `d_type` + `fstatat` on dirfd,
  parallel metadata slices, `FICLONE` / `copy_file_range` / sparse copy)
- Portable build: `make PORTABLE=1` (no native CPU flags)
- Fallback copy build: sources compiled with `ATX_FORCE_COPY_FALLBACK` and
  `ATX_FORCE_RENAME_FALLBACK`, so reflink, `copy_file_range`, `SEEK_HOLE`,
  and `renameat2(RENAME_NOREPLACE)` are compiled out (plain POSIX paths)

Each figure is the range of 3 runs. Times include creating the benchmark
fixtures where the harness reports `create`, but only the named operation is
reported below.

## Directory scan and sort (10,000 files)

| Operation | Native | Portable (low-end build) |
| --- | --- | --- |
| Scan + sort by name (`d_type` only) | 7.1 - 7.6 ms | 8.9 - 11.7 ms |
| Load all stats | 4.2 - 8.4 ms | 4.7 - 7.4 ms |
| Sort by name | 3.7 - 4.3 ms | 3.8 - 8.2 ms |

Scanning reads names and `d_type` only; metadata is loaded lazily. A
filesystem returning `DT_UNKNOWN` resolves kinds lazily via `fstatat` on the
open directory fd, with a per-path fallback if the fd cannot be opened. If
parallel metadata threads are unavailable (single core, small directory, or
thread-creation failure), the sequential loop produces identical results.

## Copy (64 MiB single file; 2,000 small files)

| Path | 64 MiB copy | 2,000 small files |
| --- | --- | --- |
| Native accelerated | 36.6 - 52.7 ms (1215 - 1747 MB/s) | 36.7 - 48.9 ms |
| Portable build (acceleration still compiled in) | 36.8 - 43.7 ms (1463 - 1738 MB/s) | 37.0 - 38.0 ms |
| Forced POSIX fallback (no reflink / copy_file_range / SEEK_HOLE / renameat2) | 46.0 - 55.9 ms (1145 - 1391 MB/s) | 37.1 - 45.7 ms |

The forced fallback still uses the same temp-file + atomic-rename install,
conflict policies, cancellation cleanup, and durable option as the accelerated
path; only the data-copy and no-replace install primitives change. Small-file
trees are dominated by syscall overhead, so the buffered fallback stays within
noise of the accelerated path.

## Notes

- These are microbenchmarks, not a full UI responsiveness benchmark (the GTK3
  UI arrives in Milestone 8). Cold-cache numbers depend on storage and vary
  much more than the warm-cache ranges above.
- `make bench` runs the native benchmarks; `make bench-fallback` runs the
  forced POSIX copy benchmark; `make san` runs the full suite under
  AddressSanitizer + UBSan.
- Full hardening coverage lives in `tests/test_m7.c` (large directories, deep
  trees, cancellation, permission errors, bounded search, destination symlink
  handling, full-disk simulation via `RLIMIT_FSIZE`), `tests/test_fallback.c`
  (forced POSIX copy/rename paths, sparse files, cancel cleanup, trash), and
  `tests/test_watch.c` (forced inotify fallback and stale/overflow handling).
