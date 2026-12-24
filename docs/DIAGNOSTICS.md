# Diagnostics and constellation status

ATEX is quiet by default: the CLI prints only command results and errors, and
`atex-ui` logs nothing unless started with `--debug`. There is no telemetry,
network access, daemon or hidden log file.

## `--debug` logging

```sh
atex-ui --debug [PATH]
atex-ui --debug --portal
```

With `--debug`, `atex-ui` writes diagnostic lines to stderr. Each line is
prefixed with the elapsed time in seconds since startup:

```
[atex-ui    0.123s] message
```

Format details: `[atex-ui %8.3fs] <message>\n`, using a monotonic clock
started when the logger initialises. Lines are written under `flockfile` and
flushed immediately so output from multiple threads stays intact. Without
`--debug` the logger is disabled and no diagnostics are emitted.

What is logged:

- startup: version, mode (explorer or portal), initial path; exit code when
  leaving;
- directory resolution and configuration load / load failure / loaded;
- portal attachment, bus registration, bus name acquired or lost, session bus
  problems;
- theme/appearance application and window construction;
- navigation, reload, directory scan start/done/failed;
- search start/done/canceled/failed;
- file watch: disabled, open failed, fallback reason, inotify active;
- file operations: preflight, paste, execute, finished, canceled, conflict
  policy;
- terminal: unavailable (built without libvterm), shell spawn and spawn
  failure, hide, restart, shell exit status;
- chooser open and closed (response, selected paths);
- portal: `OpenFile`/`SaveFile` requests (app id, parent, title, directory and
  multiple flags, initial folder), results, `Request.Close`, request
  rejection, bus-name lifecycle;
- window destroyed and main loop enter/exit.

`--debug` is meant for running `atex-ui` from a terminal. It does not change
file operations or behavior.

## Constellation status

ATEX participates in the ATLAS constellation through a small JSON status file,
following the ATLAS family contract v1 (see [CONTRACT.md](CONTRACT.md)). There
is no daemon, socket or broker involved.

- **File:** `<cache>/atex/status.json`, where cache is `$ATLAS_CACHE_DIR`, else
  `$XDG_CACHE_HOME`, else `~/.cache`.
- **Written:** atomically (temp file + rename), best effort. A write failure
  never fails the command or the UI; nothing is published beyond status.
- **When:** `atex --status`, `atex --json`, and by the GTK UI while running
  (at startup and navigation). The status file lets the ATLAS statusline or
  other nodes learn that ATEX is present and which directory is open without
  ATEX running; no file contents or listing entries are ever published.

Fields, in order:

| Field | Value |
| --- | --- |
| `node` | `"atex"` |
| `contract` | `1` |
| `version` | ATEX version string (for example `0.1.0`) |
| `present` | `true` |
| `pid` | Process ID that wrote the status |
| `updated` | Update timestamp |
| `cwd` | Current working directory |
| `atfind_present` | Whether an atfind index is available |
| `atfind_index` | Optional: path to the atfind index when present |

### Reading it from the CLI

```sh
atex --status        # human-readable key: value lines
atex --status --json # same JSON shape
atex --json          # machine-readable JSON
```

The human form prints `key: value` lines and summarizes atfind as
`atfind: present (<path>)` or `atfind: absent`. `atex --json` emits the same
JSON object as the status file.

### UI status bar indicator

While the UI runs it also shows a constellation indicator in the status bar:

- `atfind: index` — tooltip: `ATLAS constellation: status published;
  recursive search uses the atfind index at <path>`.
- `atfind: scan` — tooltip: `ATLAS constellation: status published; no atfind
  index, so recursive search scans directly`.

Other status bar items: a spinner while loading or searching (tooltip
`Loading folder`), the item/selection/search summary on the left, and a dim
label on the right.

## Capabilities: `atex --caps`

`atex --caps` prints the running system and which kernel accelerations were
detected:

```
system: Linux 7.3.8-zen1-1-zen x86_64
caps: linux=1 inotify=1 statx=1 copy_file_range=1 ficlone=1 openat2=1 renameat2=1 syncfs=1 seek_hole=1
```

A capability of `0` means ATEX uses the documented plain POSIX fallback for
that operation. No feature is required for correctness. `make minimal` verifies
that the headless binary links no GTK, D-Bus or GVfs libraries; `make bench`
and `make bench-fallback` measure accelerated and fallback paths.

## Common errors and messages

| Message / symptom | Meaning and remedy |
| --- | --- |
| `atex-ui: unexpected argument: …` (exit 2) | `atex-ui` accepts `[--debug] [--portal] [PATH]` only; check for a mistyped flag or a second path. |
| `atex-ui --version` | Prints `atex-ui 0.1.0` (the build's version). |
| `Terminal support unavailable (built without libvterm)` | Install libvterm development files and rebuild `make ui`; terminal controls stay disabled until then. See [Terminal](TERMINAL.md). |
| `Could not start terminal` | The shell could not be spawned; check `$SHELL` and permissions. |
| `Cannot open terminal: …` / `No terminal emulator found` | External terminal fallback failed or no known emulator is installed. |
| `Image is too large to preview` | The image exceeds the 64 MiB preview limit. |
| `Cannot preview image…` | The image could not be decoded (corrupt or unsupported format). |
| Watch unavailable messages in the status bar | inotify is unavailable or refused; ATEX falls back to manual (`F5`) or focus refresh and does not poll. |
| `Invalid file name.` | Rename/new name is empty or contains `/`; pick a valid name. |
| `File conflict` dialog | Preflight found items that already exist in the destination; choose Skip, Keep both, Replace or (for copy) Merge. |
| `Extract Archive`: `Some files already exist in the destination. Replace them?` | Overwrite confirmation; default is No. |
| Extraction error | Unsupported or malformed archive, or an entry with an absolute path, `..`, or a symlink escape was rejected. |
| `No external devices` / `No devices` / `No network locations` | Empty sidebar categories; connect a device or mount a remote. |
| `Unmounted <dev> (<fstype>) — click to mount` | Tooltip on an unmounted local partition; clicking mounts it via udisksctl/pkexec. |
| Settings save warning on close | The config file could not be written; check permissions on `$XDG_CONFIG_HOME/atex/`. |
| `portal: no session bus` in `--debug` output | The portal needs a D-Bus session bus. |
| `portal: request rejected, chooser already active` | Only one ATEX chooser may be open at a time; the second request is answered canceled. |

CLI exit codes are `0` success, `1` runtime/filesystem error and `2` usage
error. Errors include the failing path and reason, never a crash.

## Checking a build

```sh
make -j4 atex atex-ui tests/run_tests
./tests/run_tests          # full core test suite
make minimal               # headless binary links no GTK/D-Bus/GVfs
make headers               # public headers compile standalone
./atex --caps
./atex --status
./atex-ui --help
```

For UI checks, run `atex-ui` under an isolated display (for example Xvfb or a
headless Wayland compositor) rather than the active desktop session.
