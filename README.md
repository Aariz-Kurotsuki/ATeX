# ATEX — ATLAS Explorer

ATEX is the ATLAS file manager: a fast, safe, lightweight file manager built on a
headless C99 core with an optional GTK3 + Cairo desktop UI.

The core is intentionally independent of any desktop toolkit: `make` builds a
small CLI with no GTK, GVfs, Tracker, D-Bus, or daemon requirements.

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

## Desktop UI (optional)

`make ui` builds `atex-ui` when GTK3 and zlib development files are
available. The default `make` target does not build it and links no GTK
libraries; zlib is used for in-process archive extraction.

```sh
./atex-ui [PATH]
./atex-ui --debug [PATH]  # log startup, navigation and runtime events to stderr
./atex-ui --portal        # serve the XDG portal file chooser backend
```

`--debug` is meant for launching `atex-ui` from a terminal; diagnostics are
written to stderr with elapsed timestamps and nothing is logged when the flag
is absent.

The UI is a File Explorer-style shell backed only by the headless core:
custom virtualised Cairo file view (Details, List, Grid) under a tab bar
(window tab + New window), navigation row (Back/Forward/Up/Refresh), rounded
breadcrumb address bar (click any blank part of the bar, or `Ctrl+L`, to edit
the path with directory suggestions under the entry; Tab completes, Up/Down
selects, Enter opens) and search box (`Ctrl+F`); a command bar with New,
Cut/Copy/Paste, Rename, Delete, Sort, View, Filter, a Hidden toggle (also in
Filter as "Show hidden files"), an embedded Terminal toggle, an overflow menu
and a Details button; and a
grouped sidebar (Main Menu with XDG folders and bookmarks, then This PC with
Home for the complete home folder, root, mounts, Trash, and External storage /
Other devices / Network slots listing removable and gvfs mounts when present;
unmounted partitions with a local filesystem are listed from udev metadata and
mounted on click or from their context menu via udisksctl/pkexec without
polling) with active-row sync. Sidebar entries (including This PC's Home) can be
dragged to reorder them, dropped between rows or onto a category
header/section to move them to that category, and folders can be dragged
straight from the file list into the sidebar. Right-clicking a sidebar entry
offers Open, Open as Administrator, Copy Path, Pin/Unpin from Quick access, Add/Remove Favorites,
description add/edit/remove, and Remove from Sidebar; hidden entries persist
and More >
Reset Sidebar restores the defaults. The arrangement persists in
`$XDG_DATA_HOME/atex/sidebar.tsv`. Also inline rename (`F2`), New folder
(`Ctrl+Shift+N`), Cut/Copy/Paste (`Ctrl+X/C/V`) with an asynchronous
preflight preview in the conflict dialog (conflict count, item/file/folder
totals, total size, free space and destination before choosing Skip, Keep
both, Replace or Merge),
Delete-to-Trash (`Delete`) and permanent delete (`Shift+Delete`), type-ahead
selection, multi-select, context menus, inline error dialogs, and a status
bar with item/selection totals. Right-clicking empty space offers View,
Sort by, New (Folder/File), Paste, Select All, Copy Folder Path, Open in
Terminal, Show Hidden Files, Refresh and Properties; right-clicking an item
adds Open With, an Extract submenu for ZIP/TAR/TAR.GZ archives (Extract Here,
Extract to "name/", Extract to…), Copy Path and Properties. Toolbar menu
buttons such as New and Extract expand on hover after a short delay, with no
idle timers; selecting an archive enables the Extract button with the same
choices. "Open as Administrator" (sidebar/context/overflow menus) launches a new ATEX
window for that directory through pkexec with explicit argument vectors. New
file is also available as `Ctrl+Alt+N`, Select All as `Ctrl+A`,
and Properties shows name, location, file type, human-readable size with
exact bytes, size on disk, modified time, permissions and full path (plus the
item count for folders). "Extract to…" opens ATEX's own file/folder chooser
(quick-access places sidebar, editable path bar, async-scanned file list with
the same columns and icons, and Cancel/Select actions). The same chooser also
backs `atex-ui --portal` for XDG portal Open File / Save File requests
(single or multiple files, folders and Save with a name field). The picker
uses the same ATEX theme colors and reloads `atex.conf` per request. Extraction runs in process on zlib with validated entry paths
(no absolute paths, `..`, or symlink escapes), replaces files only after an
overwrite confirmation, and rejects unsupported or malformed archives with a
clear error. Details and List share Explorer-style columns (Name, Date
modified, Type and Size) with distinct file-type and folder icons, and show
sizes adaptively in B, KB, MB, GB, TB and PB as the value crosses each 1024
threshold. Pressing Enter on an image slides in a right-side preview sidebar
with the image fitted to the panel; hovering reveals a Fullscreen button (also
available by double-clicking the image), and below a separator it lists image
metadata such as type, format, dimensions, colour mode, exact size, modified
and accessed times and location. Esc closes the preview, and an in-app
fullscreen window exits on Esc, F11 or its Exit button. Grid is the default
view: large icons with an optional short description under each name. More > Settings opens a tabbed dialog with live preview and saves on
close: the Theme tab has System plus Light, Dark, Midnight, Nord, Forest and
Rose presets, a Custom mode, sixteen color pickers covering window, content,
sidebar, header/toolbar, text, accent/selection, selection text, borders,
hover/highlight, selected item, secondary text, menus/popups, tab/title tab,
status bar, scrollbar and field/button surfaces (also applied to dialogs),
and a Reset to system theme button; the Layout tab
adjusts grid icon size (48-128 px, default 88), row density
(Compact/Normal/Comfortable), sidebar width (160-400 px, default 214),
startup view (Details/List/Grid), show-hidden and the embedded terminal
panel, with Reset layout defaults;
the Folder icons tab lists the dedicated folder-icon names. The Theme tab also
has Header glass controls: Header transparency (0-80%) and Blur behind header
bars. They affect only the title/tab bar, address/name bar and command bar;
individual tabs and the rest of the window stay solid. On a compositing window
manager the bars become translucent and, when the compositor supports the
`_KDE_NET_WM_BLUR_BEHIND_REGION` hint, the background behind those bars is
blurred. Without a compositor the bars gracefully stay opaque. Everything
persists in `$XDG_CONFIG_HOME/atex/atex.conf` (`theme`, all `color_*` keys
including `color_hover`, `color_selection`, `color_text_dim`, `color_menu`,
`color_tab`, `color_status`, `color_scrollbar`, `color_field`,
`header_transparency`, `header_blur`, `density`, `sidebar_width`,
`icon_size`, `view`, `show_hidden`, `terminal`). The embedded terminal panel
is off by default (`terminal=false`); toggle it from the command bar, More
menu, Settings > Layout or `Ctrl+Shift+T`, and close or restart the shell from
its header. It starts lazily in the current folder, uses a solid themed
surface (never glass), and its shell is terminated when the panel is hidden
or the window closes. "Open in Terminal" opens this panel when libvterm is
available and otherwise falls back to an external terminal emulator.
The Home/Main Menu Quick
access view always stays on Grid and ignores layout changes. Home shows a reference-style Quick access section with only pinned
folders (the six main folders by default: Desktop, Downloads, Documents,
Pictures, Music, Videos) as horizontal tiles with a pin button and the
description as the subtitle line when set. Clicking the pin unpins the
folder; right-click a main folder or a sidebar entry for Pin/Unpin from
Quick access. Under the tiles, Favorites lists files/folders marked with
Add to Favorites from any item's context menu, and Recent lists files opened
in ATEX with name, modified time and location; both sections collapse via
their header chevrons, open on double-click, and have a context menu to
remove entries or clear Recent. Favorites and Recent live in
`$XDG_DATA_HOME/atex/favorites.tsv` and `$XDG_DATA_HOME/atex/recent.tsv`.
Pins live in `$XDG_DATA_HOME/atex/pins.tsv`. Typing in search filters the
current folder immediately (atfind-compatible smart-case name matching);
pressing Enter runs a bounded, cancellable recursive search from the current
folder, streaming up to 500 results into the view using atfind when an index
is present and the direct scan otherwise. Search runs on a worker thread, shows
the query count and backend in the status bar, and Esc (or clearing the field)
returns to the folder. The status bar also shows the constellation indicator
(`atfind: index` or `atfind: scan`) alongside the published ATEX status file.
Add, edit or remove a description from any item's
context menu, up to 160 characters. Descriptions live in
`$XDG_DATA_HOME/atex/descriptions.tsv` and follow renames, moves and deletes
made in the UI.
Folder scans run on a short-lived worker thread, so the window stays
responsive and shows an animated loading state/status spinner instead of
freezing on slow or large directories. Listings are installed as soon as names
and `d_type` are read; size, modified time and any missing kind metadata are
then filled on a background worker (parallel `fstatat` slices for big folders)
and applied only if the view is still showing that scan; stale results from
earlier navigation or refresh are discarded by a generation token. Drawing
never opens directories or calls `stat`, selection totals come from cached
listing metadata, status cache writes are deferred and coalesced, and image
preview/fullscreen decoding happens asynchronously with a fade-in. Lightweight
transitions (hover highlight fade, view content fade, loading spinner, CSS
button/sidebar transitions and preview slide-in) stop their timers as soon as
they finish. Directory changes use the existing inotify watch on demand; if
watching is unavailable the UI says so and falls back to manual or focus
refresh without polling. Thumbnails stay off by default
(`thumbnails=false` in config). File-view icons use the
colorful Adwaita icon theme (so folders stay blue regardless of the active
desktop theme) with built-in Cairo fallback glyphs. Folders named Desktop,
Documents, Downloads, Music, Pictures, Videos, Projects, Public, Templates,
Home, Trash or Bookmarks (plus common aliases such as Document, Download,
Picture, Photos, Video, Movies, Project and Template, case-insensitive) show
their dedicated Adwaita icon in Grid, List, Details, Quick access tiles,
Favorites, Recent and the sidebar, while other folders keep the standard
folder icon; the sidebar and window title use the matching symbolic icon when
available. Closing the window stops the watch and leaves no daemon or
background service running.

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
stable core boundary the GTK3 UI will build on:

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

core freeze/hardening and the GTK3 UI follow in later milestones.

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
