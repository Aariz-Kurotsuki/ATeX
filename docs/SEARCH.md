# Search and filtering

ATEX has two levels of search: an instant in-memory filter for the current
folder, and a bounded, cancellable recursive search started with `Enter`. Both
are available from the GTK UI and through the headless CLI.

## UI: filter and recursive search

The search box sits at the end of the navigation row (`Ctrl+F` focuses it).

- **While you type**, the current folder is filtered immediately. Matching is
  smart-case name matching against basenames (case-insensitive unless the
  pattern contains an uppercase letter), compatible with atfind/CLI search
  syntax. No filesystem traversal happens for this step.
- **Pressing `Enter`** starts a recursive search from the current folder on a
  worker thread (GTK `GTask`). Results stream into the file view as they
  arrive. The UI uses a maximum depth of 32 and a limit of 500 results.
- **Status feedback** — the status bar shows `Searching for “q”…` while
  running, then `N match(es) for “q”   atfind|scan`; when the result limit was
  reached, it appends `(truncated)`. A spinner shows while the search runs.
- **Stopping** — pressing `Esc` stops the search and restores the current
  folder. Clearing the search field also returns to the folder. Results from a
  canceled search are not applied.

The constellation indicator in the status bar shows which backend recursive
search will use: `atfind: index` when an atfind index is available, or
`atfind: scan` when ATEX will scan directly (hover for a tooltip).

## Matching rules

- Matching compares the pattern against each entry's basename.
- **Smart-case**: matching is case-insensitive unless the pattern contains an
  uppercase letter; `-i` / `ignore_case` forces case-insensitive matching.
- **Wildcards** — when the pattern contains no wildcard it matches as a
  substring. When it does, it is treated as a glob supporting `*`, `?`,
  `[abc]`, `[a-z]` and `[!abc]`.
- **Hidden entries** are skipped by default; `--hidden` / `show_hidden` includes
  them. When the atfind backend is used, ATEX filters out results with hidden
  path components so it matches the direct-scan default.

## Limits and options

| Option | Default | Notes |
| --- | --- | --- |
| `max_depth` / `--maxdepth=N` | 32 | Capped at 64; valid range 1–64. |
| `limit` / `--limit=N` | 0 (unlimited) in the library | CLI default 1000; UI 500. `0` means unlimited. |
| `hidden` / `--hidden` | off | Include hidden entries. |
| `ignore_case` / `-i` | off (smart-case) | Force case-insensitive matching. |
| `mode` / `--atfind` / `--scan` | `auto` | Backend selection. |

The recursive search streams results one path at a time and never loads the
whole result tree into memory. `SIGINT`/`SIGTERM` stop a CLI search cleanly;
the JSON wrapper reports `canceled`.

## atfind index integration

ATEX never builds or maintains an index and never requires a daemon. When an
atfind index is present, recursive search prefers the atfind CLI bridge:

1. Index lookup order: `$ATFIND_INDEX`, then `$ATLAS_FIND_INDEX`, then
   `<cache>/atfind/index.bin`, where cache is `$ATLAS_CACHE_DIR` →
   `$XDG_CACHE_HOME` → `~/.cache`.
2. ATEX runs `atfind --index <index> --in <PATH> -0 -- <QUERY>` and reads the
   NUL-separated stream with bounded memory, filtering hidden components.
3. If `atfind` is missing, fails, or the index returns no results yet, ATEX
   automatically falls back to the direct bounded directory scan.
4. `--scan` (and `mode=scan`) never spawns atfind.

An index that is missing or broken only degrades to the scan; it never fails
the search.

## CLI

```sh
atex search [--atfind|--scan] [--json] [--hidden] [-i]
           [--limit=N] [--maxdepth=N] QUERY [PATH]
```

`PATH` defaults to the current directory. Results are written one per line
(`-0`-style streaming for atfind, plain paths for the scan). Errors include the
failing path and exit with code 1; usage errors exit 2.

`--json` wraps the stream:

```json
{
  "query": "*.png",
  "root": "/home/user/Pictures",
  "results": ["/home/user/Pictures/a.png"],
  "source": "scan",
  "count": 1,
  "truncated": false,
  "canceled": false
}
```

- `source` is `atfind` or `scan`.
- `count` is the number of returned results.
- `truncated` is true when `limit` stopped the search early.
- `canceled` is true when a signal interrupted the search.
- Invalid byte sequences in names are replaced with U+FFFD in JSON; plain
  output preserves raw bytes.

### Folder filter in the CLI

```sh
atex ls [--filter=PATTERN] ...
```

filters the current listing in memory before any metadata stats are loaded,
using the same smart-case substring/glob rules described above. `--json`
applies the same filtering to the JSON listing.

## Troubleshooting

- **Search scans instead of using atfind** — no index was found at the
  expected paths, the `atfind` binary is unavailable, it failed, or it returned
  no results. Install atfind and build its index for the folder, or set
  `ATFIND_INDEX`.
- **Fewer results than expected** — the UI limit is 500 results and depth 32;
  use the CLI with `--limit=0 --maxdepth=64` for a wider search.
- **Hidden files are missing** — enable Show hidden files or pass `--hidden`.
- **Case sensitivity** — smart-case makes an all-lowercase pattern
  case-insensitive; a pattern with an uppercase letter is case-sensitive. Use
  `-i` to force case-insensitive matching.
