# ATEX — ATLAS Explorer

ATEX is the ATLAS file manager: a fast, safe, lightweight file manager built on a
headless C99 core with an optional GTK UI later.

The core is intentionally independent of any desktop toolkit: `make` builds a
small CLI with no GTK, GVfs, Tracker, D-Bus, or daemon requirements.

## Build and test

```sh
make              # build ./atex (headless CLI)
make PORTABLE=1   # build without native CPU tuning
make test         # run core tests
make san          # run tests/build with AddressSanitizer + UBSan
make install      # install atex into /usr/local/bin
```

## Current foundation

```
atex --version
atex --caps
atex ls [-a] [-l] [--json] [--sort=name|size|type|modified] [--reverse]
        [--no-dirs-first] [PATH]
atex stat [--json] PATH
atex places [--json]
```

The core provides error handling, lexical path helpers, XDG/ATLAS directory
resolution, optional config loading, atomic file writes, runtime capability
probes, JSON-safe string escaping, and a read-only filesystem layer:

- Directory scan reads names and `d_type` only (no stats on the first pass).
  Metadata is loaded lazily; sorting by size/modified loads stats, and a
  filesystem returning `DT_UNKNOWN` is resolved with a lazy `fstatat`.
- Natural, numeric-aware sorting (case-insensitive, raw-byte tie-break) with
  directories-first, hidden filtering, size/type/modified keys.
- Symlinks are never followed implicitly; `stat` and listing metadata use
  `lstat`, and symlink targets are read only on request.
- Plain `ls` prints raw filename bytes; `--json` always emits valid UTF-8 JSON,
  replacing invalid byte sequences in names with U+FFFD.

### Hardware/software optimizations in use

| Optimization | Where used | Fallback |
| --- | --- | --- |
| `-march=native` | Default build on x86_64 only | `make PORTABLE=1` disables it |
| `d_type` from `readdir` | Directory scan kind detection | Lazy `fstatat` when `DT_UNKNOWN` |
| `fstatat` on an open directory fd | Batch metadata loading | Per-entry path `lstat` if the fd cannot be opened |

Everything else currently uses plain POSIX/C99. Future accelerations (`FICLONE`,
`copy_file_range`, `statx`, `openat2`, `renameat2`, `syncfs`, inotify) are
feature-probed at runtime and always keep a plain fallback; see `atex --caps`.
Currently all probes report available on this machine.

Benchmark (`make bench`, 10,000 files): scan+sort (names only) ~9 ms, stat all
~8 ms, single sort ~4 ms.

The navigation model provides places (Home, XDG user dirs from
`user-dirs.dirs`, root, Trash, GTK bookmarks with percent-decoding, and local
mounts from `/proc/self/mounts`), bounded back/forward history, Up, and
lexical breadcrumb paths. Missing or malformed optional files are skipped;
they never make startup fail.

CLI exit codes: `0` success, `1` runtime/filesystem error, `2` usage error.
Errors include the failing path and reason, never a crash.

Safe file operations, trash, inotify watching, optional `atfind` search
integration, `status.json`, and the GTK UI follow in later milestones.

## Rules

- No background service, daemon, timer, or polling loop.
- Accelerations (`statx`, `copy_file_range`, `FICLONE`, `openat2`, `renameat2`,
  `syncfs`, native CPU flags) are detected at runtime or build time and always
  have a plain POSIX fallback.
- Old or minimal Linux systems remain usable; the primary setup gets the fastest
  path available.
- Local-only by default: no telemetry, network calls, or accounts.

## License

MIT — see [LICENSE](LICENSE).
