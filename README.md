# ATEX — ATLAS Explorer

ATEX is the ATLAS file manager: a fast, safe, lightweight file manager built on a
headless C99 core with an optional GTK3 + Cairo desktop UI.

The core is intentionally independent of any desktop toolkit: `make` builds a
small CLI with no GTK, GVfs, Tracker, D-Bus, or daemon requirements.

![ATEX desktop UI in a blue Rose-style light theme — Home with pinned Quick access folders](docs/atex-desktop.png "width=900")

## Documentation

| Guide | Contents |
| --- | --- |
| [Desktop UI](docs/UI.md) | Layout, navigation, sidebar, Quick access, views, preview, menus, settings/themes, panel glass, extraction, file conflicts, limits and troubleshooting. |
| [Keybindings](docs/KEYBINDINGS.md) | All shortcuts and mouse actions for the window, file view, preview, terminal and picker. |
| [Configuration](docs/CONFIGURATION.md) | `atex.conf` format, every key/default/range, theme presets, data files and environment variables. |
| [Embedded terminal](docs/TERMINAL.md) | Terminal panel, shell startup, scrolling, copy/paste, restart/exit, libvterm-less builds. |
| [Search](docs/SEARCH.md) | Instant filter, recursive search, atfind integration, match syntax, bounds, CLI and JSON. |
| [File picker and portal](docs/PICKER.md) | ATEX chooser, XDG portal backend, install and troubleshooting. |
| [Diagnostics](docs/DIAGNOSTICS.md) | `--debug` logging, constellation status, `--caps`, common messages. |
| [Status / JSON contract](docs/CONTRACT.md) · [Benchmarks](docs/BENCHMARKS.md) | ATLAS contract v1 and measurement details. |

Full index: [docs/README.md](docs/README.md).

## Build and test

```sh
make              # build ./atex (headless CLI, no desktop dependencies)
make ui           # build ./atex-ui (optional GTK3 + Cairo desktop UI)
make PORTABLE=1   # build without native CPU tuning
make test         # run all core, filesystem, model, ops, watch, query, status, hardening, and fallback tests
make san          # build and run the full test suite under AddressSanitizer + UBSan
make bench        # run scan and copy benchmarks
make bench-fallback # copy benchmark with accelerated paths compiled out
make headers      # compile each public header standalone
make minimal      # verify the headless binary links no GTK/D-Bus/GVfs libs
make install      # install the headless atex CLI into /usr/local/bin
make install-ui   # install atex-ui, desktop entry, and icon into /usr/local
make install-all  # install CLI and desktop UI system-wide (PREFIX=/usr/local)
```

`make install-all PREFIX=/usr` or `DESTDIR=/some/staging` works for packaged
system installs. The desktop entry registers ATEX as a file manager for
directories; `atex-ui` finds its icon from the installed hicolor PNG sizes
under `icons/` (16 to 512 px). `install-ui` also installs the ATEX XDG portal
file-chooser backend (`atex.portal` and its D-Bus service). Point
`org.freedesktop.impl.portal.FileChooser` at `atex` in
`xdg-desktop-portal/portals.conf` to use ATEX for app file pickers.
`install-ui` refreshes the desktop and icon caches for real installs;
`make uninstall` accepts the same `PREFIX`/`DESTDIR` values and refreshes
them again.

## Desktop UI (optional)

`make ui` builds `atex-ui` when GTK3 and zlib development files are
available; libvterm adds the embedded terminal panel when present. The default
`make` target does not build it and links no GTK libraries. The UI is a File
Explorer-style shell backed only by the headless core.

```sh
./atex-ui [PATH]
./atex-ui --debug [PATH]  # log startup, navigation and runtime events to stderr
./atex-ui --portal        # serve the XDG portal file chooser backend
```

`--debug` is meant for launching `atex-ui` from a terminal; diagnostics go to
stderr with elapsed timestamps and nothing is logged when the flag is absent.

### At a glance

- **Layout** — tab/title bar (window tab, New window), navigation row
  (Back/Forward/Up/Refresh, breadcrumb address bar with `Ctrl+L` path editing
  and suggestions, search box), command bar (New, Cut/Copy/Paste, Rename,
  Delete, Extract, Sort, View, Filter, Hidden toggle, Terminal toggle, More,
  Details), grouped sidebar, Cairo file view, optional preview panel and
  embedded terminal, and a status bar. See [docs/UI.md](docs/UI.md).
- **Sidebar** — Main Menu (Home + XDG folders/bookmarks), This PC (full Home,
  root, mounts, Trash), External storage, Other devices and Network slots.
  Unmounted local partitions mount on click via udisksctl/pkexec without
  polling. Entries can be reordered by drag, moved between categories, and
  folders can be dragged in from the file list. Hidden entries persist in
  `$XDG_DATA_HOME/atex/sidebar.tsv`; More > Reset Sidebar restores defaults.
- **Quick access (Home)** — fixed Grid view with pinned folder tiles (Desktop,
  Downloads, Documents, Pictures, Music, Videos by default) showing optional
  descriptions and a pin chip under each description (or name), plus
  collapsible Favorites and Recent sections. Pins, favorites,
  recent files and descriptions live in `$XDG_DATA_HOME/atex/` (`pins.tsv`,
  `favorites.tsv`, `recent.tsv`, `descriptions.tsv`).
- **File view** — virtualised Cairo Details, List and Grid modes; adaptive
  B–PB sizes, natural numeric-aware sorting (directories first), dedicated
  Adwaita folder icons by name (plus aliases, case-insensitive) with Cairo
  fallbacks, inline `F2` rename, type-ahead, multi-select, drag-and-drop and
  context menus. The full key list is in [docs/KEYBINDINGS.md](docs/KEYBINDINGS.md).
- **File operations** — Cut/Copy/Paste with an async preflight in the conflict
  dialog (Skip, Keep both, Replace, Merge), Delete-to-Trash and permanent
  delete, New folder/file, Open With, Properties, and Open as Administrator
  through pkexec with argument vectors (never shell strings).
- **Archive extraction** — in process on zlib for ZIP, tar and tar.gz with
  content detection, path validation (no absolute paths, `..` or symlink
  escapes) and overwrite confirmation. The Extract menu offers Extract Here,
  `Extract to "<stem>/"` and Extract to… (ATEX chooser).
- **Preview** — `Enter` on an image slides in a 360 px sidebar with async
  decode, fade-in, fullscreen view and metadata (type, format, dimensions,
  colour mode, exact size, timestamps, location). `Esc` closes it.
- **Search** — typing filters the current folder instantly; `Enter` runs a
  bounded (500 results, depth 32) cancellable recursive search using atfind
  when an index exists and direct scanning otherwise. See
  [docs/SEARCH.md](docs/SEARCH.md) and the status-bar constellation indicator
  (`atfind: index` or `atfind: scan`).
- **Settings & themes** — More > Settings is a tabbed dialog with live preview
  that saves on close: System plus the ATLAS Black and White families (Black,
  Black · Blue, Black · Gold, Black · Rose, White, White · Blue, White · Gold,
  White · Rose — pure black/white canvases where the accent variants tint only
  selection, hover and focus details), plus Light, Dark, Midnight, Nord, Forest
  and Rose presets, Custom mode with 16 colour pickers also applied to dialogs,
  panel glass controls (Header and Sidebar transparency 0–80% and compositor
  blur affecting only the title/tab, address, command bars and sidebar, opaque
  content and opaque fallback), layout controls
  (icon size 48–128 px, density, sidebar width 160–400 px, default view, hidden
  files, terminal) and Reset buttons. Everything persists in
  `$XDG_CONFIG_HOME/atex/atex.conf`; see
  [docs/CONFIGURATION.md](docs/CONFIGURATION.md).
- **Embedded terminal** — off by default (`terminal=false`); toggled from the
  command bar, More, Settings > Layout or `Ctrl+Shift+T`. Spawns the shell
  lazily in the current folder, uses a solid themed surface, and terminates
  the shell on hide or window close. Without libvterm the controls are
  disabled and Open in Terminal falls back to external emulators. See
  [docs/TERMINAL.md](docs/TERMINAL.md).
- **File picker & portal** — the same chooser backs `Extract to…` and
  `atex-ui --portal` (Open File, Save File, folders, multiple selection) using
  the ATEX theme and reloading `atex.conf` per request. See
  [docs/PICKER.md](docs/PICKER.md).
- **Responsiveness** — folder scans run on short-lived workers and install
  names first, then fill metadata on a background worker; stale results are
  discarded by generation token; previews decode asynchronously; animations
  stop their timers when finished. Directory changes use an on-demand inotify
  watch with manual/focus fallback and no polling. Thumbnails stay off by
  default (`thumbnails=false`, reserved in this release). Closing the window
  stops the watch and leaves no daemon or background service running.

## Current foundation

```
atex --version
atex --caps
atex --status [--json]
atex --json
atex ls [-a] [-l] [--json] [--filter=PATTERN]
        [--sort=name|size|type|modified] [--reverse]
        [--no-dirs-first] [PATH]
atex stat [--json] PATH
atex places [--json]
atex mkdir [-p] PATH...
atex cp [-r] [--conflict=POLICY] [--durable] [--follow-symlinks] SRC... DST
atex mv [--conflict=POLICY] [--durable] [--follow-symlinks] SRC... DST
atex rm [-r] [--trash] PATH...
atex preflight [-r] [--follow-symlinks] SRC... DST
atex watch [--once] [--coalesce=MS] [--timeout=MS] [PATH]
atex search [--atfind|--scan] [--json] [--hidden] [-i]
           [--limit=N] [--maxdepth=N] QUERY [PATH]
```

The core provides error handling, lexical path helpers, XDG/ATLAS directory
resolution, optional config loading, atomic file writes, runtime capability
probes, JSON-safe string escaping, and a read-only filesystem layer. Public
module headers under `src/core`, `src/fs`, `src/model`, `src/ops`, `src/watch`,
`src/query`, and `src/status` compile standalone (`make headers`) and form the
stable core boundary the GTK3 UI builds on:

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
| Parallel metadata slices (pthreads, up to 4) | Big-directory `ls -l`/size/mtime loads (>=256 entries, multi-core) | Sequential loop on small dirs, single-core, or thread-creation failure; threads live only for the call |
| `openat`/`fstatat`/`unlinkat` dirfd paths | Fresh-tree copy, recursive delete, preflight | Full-path `lstat`/`unlink` fallback on `DT_UNKNOWN` or races |
| `FICLONE` reflink | Copy engine tries it first (btrfs/XFS) | `copy_file_range`, then buffered `pread`/`pwrite` |
| `copy_file_range` | Kernel-side copy, 1 MiB chunks | Buffered `pread`/`pwrite` loop on `ENOSYS`/`EXDEV`/`EINVAL`/`EOPNOTSUPP` |
| `SEEK_DATA`/`SEEK_HOLE` | Sparse-aware buffered copy | Plain sequential buffered copy |
| `renameat2(RENAME_NOREPLACE)` | Conflict-safe installs and trash names | `lstat` check + `rename` |
| Linux inotify, nonblocking + close-on-exec | On-demand `atex watch`/UI refresh signal | Manual/focus refresh with a clear "watch unavailable" reason; no polling loop |
| `atfind` filename index bridge | `atex search` when an atfind index exists (NUL-streamed, bounded memory) | Bounded, cancellable direct directory scan |
| Worker-thread directory scan + background stats | GTK UI navigation, refresh, large directories, preview decode | Synchronous scanner in the headless CLI; UI falls back to showing cached/partial rows while stats load |

Copy and move use temp files/directories next to the target plus atomic
`rename`; cross-filesystem moves copy durably, then delete the source only
after success. `--durable` adds `fsync` on copied files and destination
directories (unsupported filesystems ignore the directory sync). Trash follows
the freedesktop spec (`$XDG_DATA_HOME/Trash`, or mount-local `.Trash-$uid` with
a relative `Path=`) and writes `.trashinfo` before moving the entry. Missing
kernel features degrade to plain POSIX without changing correctness; see
`atex --caps`.

Benchmark (`make bench`): 10,000-file scan+sort ~7 ms (portable build
~9-12 ms), stat all ~4-8 ms, single sort ~3-8 ms; 64 MiB copy ~37-53 ms native
and ~46-56 ms under the forced POSIX fallback, and 2,000 small-file tree copy
~37-49 ms in both modes. On the same 2,000-file tree, recursive delete ties
`rm -rf` (~50 ms) and `preflight` ties `find | wc -l` (~4.3 ms) while also
counting bytes and checking free space. Full M7 measurements and method are in
`docs/BENCHMARKS.md`.

### Safe file operations

- Conflict policies: `fail` (default), `skip`, `replace`, `keep-both`, and
  `merge` (directories merge recursively; non-directory conflicts keep the
  existing entry and store the incoming one as `name (1)`).
- Symlinks are copied as links by default; `--follow-symlinks` follows them
  with loop detection. Odd filenames (spaces, newlines, non-UTF-8) are handled
  as opaque bytes.
- Deletion is permanent by default in the CLI (`rm`); `--trash` uses the
  freedesktop trash. `rm` refuses `/`, `.`, and `..`.
- `preflight` reports entry/file/dir counts, bytes, conflicts, missing and
  unreadable entries, unsupported types, and free space without changing
  anything.
- Recursive copies build the tree through directory fds in a private temp
  directory (`0700`), then install the whole tree with one atomic rename; this
  avoids per-file temp files and path re-resolution while keeping the
  destination invisible until complete. Single-file copies still use a temp
  file plus atomic rename.
- Big-directory metadata loading uses short-lived pthreads only while the call
  is active (never a daemon or idle pool); small directories and single-core
  systems stay sequential.
- Cancellation checks run between chunks and entries; canceled operations
  remove their partial temp files and never leave a partial destination.

### On-demand watch

- `atex watch [--once] [--coalesce=MS] [--timeout=MS] [PATH]` watches one
  directory non-recursively while the command runs and prints one
  `refresh PATH changes=... overflow=... stale=...` line per coalesced burst.
  `--once` exits after the first refresh, `--timeout=MS` bounds the session,
  and SIGINT/SIGTERM shut down cleanly with exit code 0.
- The watcher owns one `inotify_init1(IN_NONBLOCK | IN_CLOEXEC)` fd and one
  watch descriptor, created on open and closed on exit. Idle CPU is zero:
  callers block in `poll()` with timeout `-1` when no events are pending, and
  a short idle debounce (default 80 ms, capped at 500 ms under continuous
  events) exists only while events are pending. There is no daemon, thread,
  timer object, or polling loop.
- Events are coalesced into create/delete/modify/attrib/move categories.
  Queue overflow is reported as `overflow=1`; removed/moved/ignored watches
  set a sticky `stale=1` "may be stale" hint and fall back to manual refresh.
- If inotify is missing, disabled by old kernels, or refused by watch limits,
  open still succeeds in fallback mode (`atex watch` reports the reason and
  exits 0 instead of refusing to run). Invalid or missing target paths are
  still normal runtime errors (exit 1).

### Filter, search, and constellation status

- `atex ls --filter=PATTERN` filters the current listing in memory, before any
  metadata stats are loaded. Matching is smart-case (case-insensitive unless
  the pattern has an uppercase letter), substring when there are no wildcards,
  or glob when using `* ? [abc] [a-z] [!abc]`.
- `atex search [--atfind|--scan] [--json] [--hidden] [-i] [--limit=N]
  [--maxdepth=N] QUERY [PATH]` searches recursively and streams results one
  path at a time (never loads the whole result tree). Defaults: hidden entries
  skipped, `--limit=1000` (0 = unlimited), `--maxdepth=32` (capped at 64).
  `--json` wraps the stream with `query`, `root`, `results`, `source`
  (`atfind` or `scan`), `count`, `truncated`, and `canceled`; SIGINT/SIGTERM
  stop a search cleanly.
- When an atfind index is present at `$ATFIND_INDEX`, `$ATLAS_FIND_INDEX`, or
  `<cache>/atfind/index.bin` (cache = `$ATLAS_CACHE_DIR` → `$XDG_CACHE_HOME` →
  `~/.cache`), search uses `atfind --index ... --in PATH -0 -- QUERY` and
  filters hidden components to match ATEX defaults. If atfind is missing,
  fails, or returns no results yet, the direct bounded scan takes over
  automatically; `--scan` never spawns atfind. No index is ever built or
  maintained by ATEX, and no daemon is required.
- `atex --status` (human) and `atex --json` (machine) use the same contract v1
  serialization written atomically to `<cache>/atex/status.json`:
  `node`, `contract`, `version`, `present`, `pid`, `updated`, `cwd`, and
  optional `atfind_present`/`atfind_index`. Publishing is best-effort and never
  fails the command. The status file lets the statusline or other ATLAS nodes
  learn ATEX is present and which directory is open without ATEX running; no
  file contents or listing entries are published.

### Integration (ATLAS constellation)

- **Publishes:** `<cache>/atex/status.json`, `atex --status`, and
  `atex --json` using the same contract v1 serialization (see
  `docs/CONTRACT.md`).
- **Consumes:** optional atfind index/status for search and presence
  (`atfind_present`); missing or broken atfind degrades to the direct scan.
- **Hook:** `atex --json` or read `<cache>/atex/status.json`; no daemon,
  socket, polling loop, or hard dependency.

The navigation model provides places (Home, XDG user dirs from
`user-dirs.dirs`, root, Trash, GTK bookmarks with percent-decoding, and local
mounts from `/proc/self/mounts`), bounded back/forward history, Up, and
lexical breadcrumb paths. Missing or malformed optional files are skipped;
they never make startup fail.

CLI exit codes: `0` success, `1` runtime/filesystem error, `2` usage error.
Errors include the failing path and reason, never a crash.


## Rules

- No background service, daemon, timer, or polling loop.
- Accelerations (`statx`, `copy_file_range`, `FICLONE`, `openat2`, `renameat2`,
  `syncfs`, native CPU flags) are detected at runtime or build time and always
  have a plain POSIX fallback.
- Old or minimal Linux systems remain usable; the primary setup gets the fastest
  path available.
- Local-only by default: no telemetry, network calls, or accounts.

## License

Copyright (c) 2026 Aariz-Kurotsuki.

GNU General Public License v3.0 only (GPL-3.0-only) — see [LICENSE](LICENSE).
